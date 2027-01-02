module;
#include <mthread/macros.hpp>

#include "chase_lev.hpp"
#include "eventcount.hpp"

module mthread.exec;

import std;
import mthread.time;
import mthread.fn;
import mthread.os;

namespace mthread::abi {

int exec_abi_version() noexcept {
    return (MTHREAD_VERSION_MAJOR * 10000) + (MTHREAD_VERSION_MINOR * 100) + MTHREAD_VERSION_PATCH;
}

} // namespace mthread::abi

namespace mthread::exec {

namespace {

inline constexpr std::uint32_t max_lifo_streak = 3;
inline constexpr int spin_iterations = 32;
inline constexpr int yield_iterations = 8;

struct work_item {
    priority prio{priority::normal};
    std::uint64_t seq{0};
    time_point enqueued_at{};
    std::shared_ptr<task_shared_base> shared;
    fn::unique_fn<bool() noexcept> run_once;
    std::optional<duration> repeat_interval{};
};

struct scheduled_item {
    time_point run_at{};
    std::uint64_t seq{0};
    work_item* item{nullptr};
};

struct scheduled_min_heap_cmp {
    [[nodiscard]] bool operator()(const scheduled_item& a, const scheduled_item& b) const noexcept {
        return a.run_at > b.run_at || (a.run_at == b.run_at && a.seq > b.seq);
    }
};

struct xoshiro128pp {
    std::array<std::uint32_t, 4> s{};

    [[nodiscard]] static constexpr std::uint32_t rotl(std::uint32_t x, int k) noexcept {
        return (x << k) | (x >> (32 - k));
    }

    explicit xoshiro128pp(std::uint64_t seed) noexcept {
        auto splitmix = [](std::uint64_t& x) noexcept {
            x += 0x9e3779b97f4a7c15ULL;
            std::uint64_t z = x;
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
            return static_cast<std::uint32_t>(z ^ (z >> 31));
        };
        s[0] = splitmix(seed);
        s[1] = splitmix(seed);
        s[2] = splitmix(seed);
        s[3] = splitmix(seed);
        if ((s[0] | s[1] | s[2] | s[3]) == 0) {
            s[0] = 1;
        }
    }

    [[nodiscard]] std::uint32_t next() noexcept {
        const std::uint32_t result = rotl(s[0] + s[3], 7) + s[0];
        const std::uint32_t t = s[1] << 9;
        s[2] ^= s[0];
        s[3] ^= s[1];
        s[1] ^= s[2];
        s[0] ^= s[3];
        s[2] ^= t;
        s[3] = rotl(s[3], 11);
        return result;
    }
};

struct alignas(cache_line_size) injection_shard {
    std::atomic<std::size_t> count{0};
    alignas(cache_line_size) std::mutex mtx;
    std::array<std::deque<work_item*>, 3> lanes;
};

struct alignas(cache_line_size) worker_slot {
    chase_lev_deque<work_item*> deque{64};
    work_item* lifo_slot{nullptr};
    std::uint32_t lifo_streak{0};
    std::mutex task_mtx;
    std::shared_ptr<task_shared_base> current_task;
};

struct active_worker_ctx {
    pool_shared* pool{nullptr};
    std::size_t index{0};
};

thread_local active_worker_ctx g_active_worker{};

struct active_worker_guard {
    active_worker_ctx prev;

    active_worker_guard(pool_shared* pool, std::size_t index) noexcept : prev(g_active_worker) {
        g_active_worker = active_worker_ctx{.pool = pool, .index = index};
    }

    ~active_worker_guard() noexcept { g_active_worker = prev; }

    active_worker_guard(const active_worker_guard&) = delete;
    active_worker_guard& operator=(const active_worker_guard&) = delete;
};

void destroy_work_item(work_item* w, bool request_cancel) noexcept {
    if (w == nullptr) {
        return;
    }
    if (request_cancel && w->shared) {
        w->shared->request_stop();
    }
    delete w;
}

void destroy_work_items(std::vector<work_item*>& items, bool request_cancel) noexcept {
    for (work_item* w : items) {
        destroy_work_item(w, request_cancel);
    }
    items.clear();
}

} // namespace

struct scope_state {
    std::mutex mtx;
    stop_source stop_src{};
    bool cancelled_all{false};
    error first_error{};
    std::shared_ptr<pool_shared> pool{};
    std::vector<std::shared_ptr<task_shared_base>> tasks{};
};

struct alignas(cache_line_size) pool_shared {
    // Aging thresholds: promote low->normal after 100ms, normal->high after 250ms.
    static constexpr duration age_step_1 = std::chrono::milliseconds(100);
    static constexpr duration age_step_2 = std::chrono::milliseconds(250);

    std::mutex mtx;
    pool_state state{pool_state::open};
    error init_error{};
    pool_options opts{};
    std::size_t requested_count{0};
    std::size_t spawned_count{0};
    std::size_t shard_count{1};
    std::size_t shard_mask{0};
    bool stop_mode{false};
    bool joiner_active{false};

    std::vector<scheduled_item> scheduled;
    std::vector<os::os_thread> threads;
    std::vector<std::thread::id> worker_ids;

    std::unique_ptr<worker_slot[]> workers;
    std::unique_ptr<injection_shard[]> shards;
    eventcount park_ec;

    cache_aligned<std::atomic<pool_state>> atomic_state{pool_state::open};
    cache_aligned<std::atomic<bool>> atomic_stop_mode{false};
    cache_aligned<std::atomic<bool>> shutdown_barrier_done{false};
    cache_aligned<std::atomic<bool>> has_scheduled{false};
    cache_aligned<std::atomic<std::size_t>> queued_count{0};
    cache_aligned<std::atomic<std::uint64_t>> next_seq{1};
    cache_aligned<std::atomic<std::size_t>> next_shard{0};

    explicit pool_shared(std::size_t requested, pool_options options)
        : opts(options), requested_count(requested),
          shard_count(std::bit_ceil(std::clamp<std::size_t>(requested, 1, 8))),
          shard_mask(shard_count - 1),
          workers(std::make_unique<worker_slot[]>(std::max<std::size_t>(1, requested))),
          shards(std::make_unique<injection_shard[]>(shard_count)) {}

    ~pool_shared() {
        for (std::size_t i = 0; i < requested_count; ++i) {
            destroy_work_item(std::exchange(workers[i].lifo_slot, nullptr), true);
            work_item* w = nullptr;
            while (workers[i].deque.pop(w)) {
                destroy_work_item(w, true);
            }
        }
        for (std::size_t s = 0; s < shard_count; ++s) {
            for (auto& lane : shards[s].lanes) {
                while (!lane.empty()) {
                    work_item* w = lane.front();
                    lane.pop_front();
                    destroy_work_item(w, true);
                }
            }
        }
        for (auto& sched : scheduled) {
            destroy_work_item(std::exchange(sched.item, nullptr), true);
        }
    }

    [[nodiscard]] error closed_or_exhausted_error() const noexcept {
        return init_error.is_error() ? init_error : error{errc::closed};
    }

    [[nodiscard]] bool is_pool_thread_locked() const noexcept {
        if (g_active_worker.pool == this) {
            return true;
        }
        const auto tid = std::this_thread::get_id();
        for (const auto id : worker_ids) {
            if (id == tid) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] static int effective_priority(const work_item& item, time_point now) noexcept {
        int p = static_cast<int>(item.prio);
        const auto waited = now - item.enqueued_at;
        if (waited >= age_step_2) {
            p = std::min(2, p + 2);
        } else if (waited >= age_step_1) {
            p = std::min(2, p + 1);
        }
        return p;
    }

    void push_injection(work_item* item, std::size_t shard_idx) {
        auto& shard = shards[shard_idx & shard_mask];
        std::scoped_lock slk(shard.mtx);
        shard.lanes[static_cast<std::size_t>(item->prio)].push_back(item);
        shard.count.fetch_add(1, std::memory_order_release);
    }

    void drain_worker_local(std::size_t worker_index) noexcept {
        std::size_t drained = 0;
        auto& slot = workers[worker_index];
        if (slot.lifo_slot != nullptr) {
            destroy_work_item(std::exchange(slot.lifo_slot, nullptr), true);
            ++drained;
        }
        work_item* w = nullptr;
        while (slot.deque.pop(w)) {
            destroy_work_item(w, true);
            ++drained;
        }
        if (drained > 0) {
            queued_count.value.fetch_sub(drained, std::memory_order_acq_rel);
        }
    }

    void promote_due_scheduled(time_point now) {
        if (!has_scheduled.value.load(std::memory_order_acquire)) {
            return;
        }
        std::vector<work_item*> ready_batch;
        std::vector<work_item*> discarded;
        {
            std::scoped_lock lk(mtx);
            while (!scheduled.empty() && scheduled.front().run_at <= now) {
                std::ranges::pop_heap(scheduled, scheduled_min_heap_cmp{});
                work_item* w = scheduled.back().item;
                scheduled.pop_back();

                bool keep = false;
                if (w != nullptr && w->shared) {
                    std::scoped_lock tlk(w->shared->mtx);
                    if (w->shared->state == task_state::pending &&
                        !w->shared->stop_src.stop_requested() &&
                        !(w->repeat_interval && state != pool_state::open)) {
                        keep = true;
                    }
                }
                if (keep) {
                    w->enqueued_at = now;
                    ready_batch.push_back(w);
                } else {
                    discarded.push_back(w);
                }
            }
            if (!ready_batch.empty()) {
                queued_count.value.fetch_add(ready_batch.size(), std::memory_order_acq_rel);
            }
            has_scheduled.value.store(!scheduled.empty(), std::memory_order_release);
        }

        if (!ready_batch.empty()) {
            const std::size_t idx = next_shard.value.fetch_add(1, std::memory_order_relaxed);
            auto& shard = shards[idx & shard_mask];
            {
                std::scoped_lock slk(shard.mtx);
                for (work_item* w : ready_batch) {
                    shard.lanes[static_cast<std::size_t>(w->prio)].push_back(w);
                }
                shard.count.fetch_add(ready_batch.size(), std::memory_order_release);
            }
            park_ec.notify(ready_batch.size() > 1);
        }
        if (!discarded.empty()) {
            destroy_work_items(discarded, true);
        }
    }

    [[nodiscard]] std::optional<time_point> earliest_scheduled() noexcept {
        if (!has_scheduled.value.load(std::memory_order_acquire)) {
            return std::nullopt;
        }
        std::scoped_lock lk(mtx);
        if (scheduled.empty()) {
            return std::nullopt;
        }
        return scheduled.front().run_at;
    }

    [[nodiscard]] work_item* pop_best_injection(time_point now, std::size_t start_shard) {
        if (queued_count.value.load(std::memory_order_acquire) == 0) {
            return nullptr;
        }
        std::size_t best_shard = shard_count;
        std::size_t best_lane = 0;
        int best_prio = -1;
        std::uint64_t best_seq = std::numeric_limits<std::uint64_t>::max();

        // Two-pass scan across non-empty shards: skip empty shards lock-free, find the highest
        // aged priority + earliest seq without holding multiple shard locks simultaneously, then
        // re-lock only the winning shard.
        for (std::size_t off = 0; off < shard_count; ++off) {
            const std::size_t s = (start_shard + off) & shard_mask;
            auto& shard = shards[s];
            if (shard.count.load(std::memory_order_acquire) == 0) {
                continue;
            }
            std::scoped_lock slk(shard.mtx);
            for (std::size_t lane = 0; lane < 3; ++lane) {
                if (shard.lanes[lane].empty()) {
                    continue;
                }
                const work_item* front = shard.lanes[lane].front();
                const int p = effective_priority(*front, now);
                if (p > best_prio || (p == best_prio && front->seq < best_seq)) {
                    best_prio = p;
                    best_seq = front->seq;
                    best_shard = s;
                    best_lane = lane;
                }
            }
        }

        if (best_shard < shard_count) {
            auto& shard = shards[best_shard];
            std::scoped_lock slk(shard.mtx);
            if (!shard.lanes[best_lane].empty() &&
                shard.lanes[best_lane].front()->seq == best_seq) {
                work_item* out = shard.lanes[best_lane].front();
                shard.lanes[best_lane].pop_front();
                shard.count.fetch_sub(1, std::memory_order_relaxed);
                return out;
            }
            // Fallback: grab highest-priority available item from the shard if the winning item was
            // raced away by another worker.
            for (std::size_t lane = 3; lane-- > 0;) {
                if (!shard.lanes[lane].empty()) {
                    work_item* out = shard.lanes[lane].front();
                    shard.lanes[lane].pop_front();
                    shard.count.fetch_sub(1, std::memory_order_relaxed);
                    return out;
                }
            }
        }

        // One more quick sweep if the winning shard emptied concurrently.
        for (std::size_t off = 0; off < shard_count; ++off) {
            const std::size_t s = (start_shard + off) & shard_mask;
            auto& shard = shards[s];
            if (shard.count.load(std::memory_order_acquire) == 0) {
                continue;
            }
            std::scoped_lock slk(shard.mtx);
            for (std::size_t lane = 3; lane-- > 0;) {
                if (!shard.lanes[lane].empty()) {
                    work_item* out = shard.lanes[lane].front();
                    shard.lanes[lane].pop_front();
                    shard.count.fetch_sub(1, std::memory_order_relaxed);
                    return out;
                }
            }
        }
        return nullptr;
    }

    [[nodiscard]] work_item* steal_from_peer(std::size_t self_idx, xoshiro128pp& rng) noexcept {
        if (requested_count <= 1) {
            return nullptr;
        }
        const std::size_t start = static_cast<std::size_t>(rng.next()) % requested_count;
        for (std::size_t off = 0; off < requested_count; ++off) {
            const std::size_t victim = (start + off) % requested_count;
            if (victim == self_idx) {
                continue;
            }
            for (int attempt = 0; attempt < 3; ++attempt) {
                work_item* stolen = nullptr;
                const steal_result res = workers[victim].deque.steal(stolen);
                if (res == steal_result::value) {
                    return stolen;
                }
                if (res == steal_result::empty) {
                    break;
                }
                cpu_pause();
            }
        }
        return nullptr;
    }

    void spill_lifo_slot(std::size_t worker_index) {
        auto& slot = workers[worker_index];
        if (slot.lifo_slot == nullptr) {
            return;
        }
        work_item* spilled = std::exchange(slot.lifo_slot, nullptr);
        if (slot.deque.push(spilled)) {
            park_ec.notify(false);
            return;
        }
        // Fallback if deque growth fails under OOM.
        const std::size_t idx = next_shard.value.fetch_add(1, std::memory_order_relaxed);
        push_injection(spilled, idx);
        park_ec.notify(false);
    }

    [[nodiscard]] work_item* try_take_work(std::size_t worker_index, time_point now,
                                           std::size_t shard_cursor, xoshiro128pp& rng) {
        auto& slot = workers[worker_index];

        // Cap consecutive LIFO fast-slot pops at 3 so ping-pong chains cannot starve the deque or
        // aged priority injection lanes.
        if (slot.lifo_slot != nullptr && slot.lifo_streak < max_lifo_streak) {
            ++slot.lifo_streak;
            return std::exchange(slot.lifo_slot, nullptr);
        }
        slot.lifo_streak = 0;

        if (work_item* inj = pop_best_injection(now, shard_cursor)) {
            return inj;
        }

        work_item* local = nullptr;
        if (slot.deque.pop(local)) {
            return local;
        }

        if (slot.lifo_slot != nullptr) {
            ++slot.lifo_streak;
            return std::exchange(slot.lifo_slot, nullptr);
        }

        return steal_from_peer(worker_index, rng);
    }

    void worker_loop(std::size_t worker_index) noexcept {
#if !MTHREAD_NO_EXCEPTIONS
        try {
#endif
            active_worker_guard ctx_guard(this, worker_index);
            if (opts.affinity == affinity_policy::round_robin) {
                (void)os::set_current_thread_affinity(worker_index, opts.affinity_offset,
                                                      opts.affinity_count);
            }
            {
                std::scoped_lock lk(mtx);
                worker_ids.push_back(std::this_thread::get_id());
            }

            const auto seed = static_cast<std::uint64_t>(worker_index + 1) ^
                              // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
                              reinterpret_cast<std::uintptr_t>(this);
            xoshiro128pp rng(seed);
            std::size_t shard_cursor = worker_index;
            auto& slot = workers[worker_index];

            for (;;) {
                if (atomic_stop_mode.value.load(std::memory_order_acquire)) {
                    drain_worker_local(worker_index);
                    return;
                }

                time_point now = clock::now();
                promote_due_scheduled(now);

                work_item* current = try_take_work(worker_index, now, shard_cursor++, rng);

                if (current == nullptr) {
                    // 3-stage idle policy: spin -> yield -> eventcount park.
                    for (int s = 0; s < spin_iterations && current == nullptr; ++s) {
                        if (atomic_stop_mode.value.load(std::memory_order_acquire)) {
                            drain_worker_local(worker_index);
                            return;
                        }
                        cpu_pause();
                        current = try_take_work(worker_index, now, shard_cursor++, rng);
                    }
                    for (int y = 0; y < yield_iterations && current == nullptr; ++y) {
                        if (atomic_stop_mode.value.load(std::memory_order_acquire)) {
                            drain_worker_local(worker_index);
                            return;
                        }
                        cpu_yield();
                        now = clock::now();
                        promote_due_scheduled(now);
                        current = try_take_work(worker_index, now, shard_cursor++, rng);
                    }
                }

                if (current == nullptr) {
                    spill_lifo_slot(worker_index);
                    const std::uint64_t epoch = park_ec.prepare_wait();
                    if (atomic_stop_mode.value.load(std::memory_order_acquire)) {
                        park_ec.cancel_wait();
                        drain_worker_local(worker_index);
                        return;
                    }
                    now = clock::now();
                    promote_due_scheduled(now);
                    current = try_take_work(worker_index, now, shard_cursor++, rng);
                    if (current != nullptr) {
                        park_ec.cancel_wait();
                    } else {
                        const bool closing_done =
                            shutdown_barrier_done.value.load(std::memory_order_acquire) &&
                            !has_scheduled.value.load(std::memory_order_acquire) &&
                            queued_count.value.load(std::memory_order_acquire) == 0;
                        if (closing_done) {
                            park_ec.cancel_wait();
                            drain_worker_local(worker_index);
                            return;
                        }
                        if (const auto next_due = earliest_scheduled()) {
                            const auto wait_dur = *next_due - now;
                            if (wait_dur <= duration::zero()) {
                                park_ec.cancel_wait();
                            } else {
                                (void)park_ec.commit_wait_for(epoch, wait_dur);
                            }
                        } else {
                            park_ec.commit_wait(epoch);
                        }
                        continue;
                    }
                }

                const std::size_t remaining_after_take =
                    queued_count.value.fetch_sub(1, std::memory_order_acq_rel) - 1;
                if (remaining_after_take == 0 &&
                    shutdown_barrier_done.value.load(std::memory_order_acquire)) {
                    park_ec.notify(true);
                }

                if (atomic_stop_mode.value.load(std::memory_order_acquire)) {
                    if (current->shared) {
                        current->shared->request_stop();
                    }
                    delete current;
                    drain_worker_local(worker_index);
                    return;
                }

                {
                    std::scoped_lock wlk(slot.task_mtx);
                    slot.current_task = current->shared;
                }

                bool should_run = false;
                bool cancel_before_run = false;
                const bool pool_open =
                    atomic_state.value.load(std::memory_order_acquire) == pool_state::open;
                {
                    std::scoped_lock tlk(current->shared->mtx);
                    if (current->shared->state == task_state::pending &&
                        !current->shared->stop_src.stop_requested() &&
                        !(current->repeat_interval && !pool_open)) {
                        current->shared->state = task_state::running;
                        current->shared->running_thread = std::this_thread::get_id();
                        should_run = true;
                    } else if (!is_final(current->shared->state)) {
                        cancel_before_run = true;
                    }
                }
                if (cancel_before_run) {
                    current->shared->finish_error(errc::cancelled);
                }

                const bool keep_repeating = should_run ? current->run_once() : false;
                if (!keep_repeating) {
                    current->run_once.reset();
                }

                {
                    std::scoped_lock wlk(slot.task_mtx);
                    slot.current_task.reset();
                }

                if (current->repeat_interval) {
                    bool reschedule = false;
                    bool cancel_after_run = false;
                    {
                        std::scoped_lock lk(mtx);
                        {
                            std::scoped_lock tlk(current->shared->mtx);
                            if (keep_repeating && state == pool_state::open && !stop_mode &&
                                !current->shared->stop_src.stop_requested() &&
                                current->shared->state == task_state::running) {
                                current->shared->running_thread = {};
                                current->shared->state = task_state::pending;
                                reschedule = true;
                            } else if (!is_final(current->shared->state)) {
                                cancel_after_run = true;
                            }
                        }
                        if (reschedule) {
                            const auto next_time =
                                time::saturating_deadline(clock::now(), *current->repeat_interval);
                            const auto seq = next_seq.value.fetch_add(1, std::memory_order_relaxed);
                            current->seq = seq;
                            scheduled.push_back(
                                scheduled_item{.run_at = next_time, .seq = seq, .item = current});
                            std::ranges::push_heap(scheduled, scheduled_min_heap_cmp{});
                            has_scheduled.value.store(true, std::memory_order_release);
                            current = nullptr;
                        }
                    }
                    if (cancel_after_run) {
                        current->shared->finish_error(errc::cancelled);
                    }
                    if (reschedule) {
                        park_ec.notify(true);
                    }
                }

                delete current;
            }
#if !MTHREAD_NO_EXCEPTIONS
        } catch (...) {
            std::abort();
        }
#endif
    }

    result<void> shutdown(shutdown_mode mode) noexcept {
#if !MTHREAD_NO_EXCEPTIONS
        try {
#endif
            std::vector<os::os_thread> to_join;
            std::vector<work_item*> cancelled_items;
            std::vector<std::shared_ptr<task_shared_base>> to_cancel;
            bool should_join = false;
            const bool immediate_stop = (mode == shutdown_mode::immediate_stop);

            {
                std::unique_lock lk(mtx);
                const bool on_worker = is_pool_thread_locked();
                if (on_worker && mode == shutdown_mode::graceful_close) {
                    return fail(errc::misuse);
                }
                if (state == pool_state::closed) {
                    return ok();
                }

                const bool worker_stop_only = (on_worker && mode == shutdown_mode::immediate_stop);

                if (state == pool_state::open) {
                    state = pool_state::closing;
                    atomic_state.value.store(pool_state::closing, std::memory_order_release);
                }

                if (immediate_stop && !stop_mode) {
                    stop_mode = true;
                    atomic_stop_mode.value.store(true, std::memory_order_release);
                }

                if (!scheduled.empty()) {
                    for (auto& sched : scheduled) {
                        if (sched.item != nullptr) {
                            cancelled_items.push_back(std::exchange(sched.item, nullptr));
                        }
                    }
                    scheduled.clear();
                    has_scheduled.value.store(false, std::memory_order_release);
                }

                if (!worker_stop_only && !joiner_active) {
                    joiner_active = true;
                    should_join = true;
                    to_join = std::move(threads);
                    threads.clear();
                }

                if (!should_join && !worker_stop_only) {
                    lk.unlock();
                    destroy_work_items(cancelled_items, true);
                    park_ec.notify(true);
                    lk.lock();
                    while (state != pool_state::closed) {
                        const std::uint64_t epoch = park_ec.prepare_wait();
                        if (state == pool_state::closed) {
                            park_ec.cancel_wait();
                            break;
                        }
                        lk.unlock();
                        park_ec.commit_wait(epoch);
                        lk.lock();
                    }
                    return ok();
                }
            }

            // Lock each injection shard in fixed index order after atomic_state=closing so no
            // concurrent external enqueue_ready can observe open again.
            std::size_t drained_queued = 0;
            for (std::size_t s = 0; s < shard_count; ++s) {
                auto& shard = shards[s];
                std::scoped_lock slk(shard.mtx);
                std::size_t shard_drained = 0;
                for (auto& lane : shard.lanes) {
                    if (immediate_stop) {
                        while (!lane.empty()) {
                            cancelled_items.push_back(lane.front());
                            lane.pop_front();
                            ++shard_drained;
                        }
                    } else {
                        for (work_item* w : lane) {
                            if (w != nullptr && w->repeat_interval && w->shared) {
                                to_cancel.push_back(w->shared);
                            }
                        }
                    }
                }
                if (shard_drained > 0) {
                    shard.count.fetch_sub(shard_drained, std::memory_order_relaxed);
                    drained_queued += shard_drained;
                }
            }
            if (drained_queued > 0) {
                queued_count.value.fetch_sub(drained_queued, std::memory_order_acq_rel);
            }

            for (std::size_t i = 0; i < requested_count; ++i) {
                std::scoped_lock wlk(workers[i].task_mtx);
                if (workers[i].current_task) {
                    if (immediate_stop || workers[i].current_task->is_repeating) {
                        to_cancel.push_back(workers[i].current_task);
                    }
                }
            }

            shutdown_barrier_done.value.store(true, std::memory_order_release);

            // Cancel tasks and destroy dropped work_items outside pool/shard mutexes.
            destroy_work_items(cancelled_items, true);
            for (const auto& t : to_cancel) {
                t->request_stop();
            }
            park_ec.notify(true);

            if (should_join) {
                for (auto& t : to_join) {
                    if (t.joinable()) {
                        if (t.is_current_thread()) {
                            t.detach();
                        } else {
                            t.join();
                        }
                    }
                }
                // If an external stop() upgraded this graceful close concurrently, drain and
                // cancel any items remaining in injection shards before publishing closed.
                if (!immediate_stop && atomic_stop_mode.value.load(std::memory_order_acquire)) {
                    std::vector<work_item*> late_cancelled;
                    std::size_t late_drained = 0;
                    for (std::size_t s = 0; s < shard_count; ++s) {
                        auto& shard = shards[s];
                        std::scoped_lock slk(shard.mtx);
                        std::size_t shard_drained = 0;
                        for (auto& lane : shard.lanes) {
                            while (!lane.empty()) {
                                late_cancelled.push_back(lane.front());
                                lane.pop_front();
                                ++shard_drained;
                            }
                        }
                        if (shard_drained > 0) {
                            shard.count.fetch_sub(shard_drained, std::memory_order_relaxed);
                            late_drained += shard_drained;
                        }
                    }
                    if (late_drained > 0) {
                        queued_count.value.fetch_sub(late_drained, std::memory_order_acq_rel);
                    }
                    destroy_work_items(late_cancelled, true);
                }
                {
                    std::scoped_lock lk(mtx);
                    state = pool_state::closed;
                    atomic_state.value.store(pool_state::closed, std::memory_order_release);
                }
                park_ec.notify(true);
            }
            return ok();
#if !MTHREAD_NO_EXCEPTIONS
        } catch (...) {
            std::abort();
        }
#endif
    }
};

void record_scope_error(scope_state& scope, error err) noexcept {
    if (!err.is_error() || err == errc::cancelled) {
        return;
    }
    std::scoped_lock lk(scope.mtx);
    if (!scope.first_error.is_error()) {
        scope.first_error = err;
    }
}

task_shared_base::~task_shared_base() {
    if (owned_thread.joinable()) {
        if (owned_thread.is_current_thread()) {
            owned_thread.detach();
        } else {
            owned_thread.join();
        }
    }
}

task_state task_shared_base::snapshot_state() noexcept {
    std::scoped_lock lk(mtx);
    return state;
}

bool task_shared_base::begin_from_pending() noexcept {
    std::scoped_lock lk(mtx);
    if (state != task_state::pending || stop_src.stop_requested()) {
        if (state == task_state::pending) {
            state = task_state::cancelled;
            err = errc::cancelled;
        }
        return false;
    }
    state = task_state::running;
    return true;
}

bool task_shared_base::register_done_waiter(task_waiter& node) noexcept {
    std::scoped_lock lk(mtx);
    if (is_final(state)) {
        return false;
    }
    MTHREAD_REQUIRE(!node.registered);
    node.prev = waiter_tail;
    node.next = nullptr;
    if (waiter_tail != nullptr) {
        waiter_tail->next = &node;
    } else {
        waiter_head = &node;
    }
    waiter_tail = &node;
    node.registered = true;
    return true;
}

void task_shared_base::unregister_done_waiter(task_waiter& node) noexcept {
    std::unique_lock lk(mtx);
    if (node.registered) {
        if (node.prev != nullptr) {
            node.prev->next = node.next;
        } else {
            waiter_head = node.next;
        }
        if (node.next != nullptr) {
            node.next->prev = node.prev;
        } else {
            waiter_tail = node.prev;
        }
        node.prev = nullptr;
        node.next = nullptr;
        node.registered = false;
        return;
    }
    if (running_waiter == &node && waiter_runner_thread != std::this_thread::get_id()) {
        cv.wait(lk, [&] { return running_waiter != &node; });
    }
}

void task_shared_base::notify_done_waiters() noexcept {
    std::unique_lock lk(mtx);
    while (waiter_head != nullptr) {
        task_waiter* w = waiter_head;
        waiter_head = w->next;
        if (waiter_head != nullptr) {
            waiter_head->prev = nullptr;
        } else {
            waiter_tail = nullptr;
        }
        w->prev = nullptr;
        w->next = nullptr;
        w->registered = false;
        const auto cb = w->on_done;
        running_waiter = w;
        waiter_runner_thread = std::this_thread::get_id();
        lk.unlock();

        if (cb != nullptr) {
            // Never dereference w after cb returns (callback may destroy owning frame).
            cb(w);
        }

        lk.lock();
        running_waiter = nullptr;
        waiter_runner_thread = {};
        cv.notify_all();
    }
}

void task_shared_base::request_stop() noexcept {
    bool became_cancelled = false;
    {
        std::scoped_lock lk(mtx);
        if (is_final(state)) {
            return;
        }
        if (state == task_state::pending) {
            state = task_state::cancelled;
            err = errc::cancelled;
            became_cancelled = true;
        }
    }
    (void)stop_src.request_stop();
    cv.notify_all();
    if (became_cancelled) {
        notify_done_waiters();
    }
}

void task_shared_base::release_nonblocking() noexcept {
    request_stop();
}

void task_shared_base::stop_and_wait_on_release() noexcept {
    request_stop();
    std::unique_lock lk(mtx);
    if (detach_on_release || running_thread == std::this_thread::get_id()) {
        return;
    }
    cv.wait(lk, [&] { return is_final(state); });
    if (owned_thread.joinable() && !owned_thread.is_current_thread()) {
        lk.unlock();
        owned_thread.join();
    }
}

void task_shared_base::finish_void() noexcept {
    bool transitioned = false;
    {
        std::scoped_lock lk(mtx);
        if (!is_final(state)) {
            state = task_state::completed;
            running_thread = {};
            transitioned = true;
        }
    }
    if (transitioned) {
        cv.notify_all();
        notify_done_waiters();
    }
}

void task_shared_base::finish_error(error e) noexcept {
    bool transitioned = false;
    std::shared_ptr<scope_state> sc;
    {
        std::scoped_lock lk(mtx);
        if (!is_final(state)) {
            err = e;
            state = (e == errc::cancelled) ? task_state::cancelled : task_state::failed;
            running_thread = {};
            // Record scope error before releasing mtx so scope_join_and_finish never observes
            // is_final(state) before first_error is visible (lock order t->mtx -> scope.mtx).
            if (e.is_error() && e != errc::cancelled) {
                if (auto locked = scope_ref.lock()) {
                    record_scope_error(*locked, e);
                }
            }
            transitioned = true;
        }
    }
    if (!transitioned) {
        return;
    }
    cv.notify_all();
    notify_done_waiters();
}

void task_shared_base::finish_value_notify() noexcept {
    cv.notify_all();
    notify_done_waiters();
}

std::shared_ptr<scope_state> make_scope_state(std::shared_ptr<pool_shared> pool) {
    auto s = std::make_shared<scope_state>();
    s->pool = std::move(pool);
    return s;
}

std::shared_ptr<pool_shared> scope_pool(const scope_state& state) noexcept {
    return state.pool;
}

stop_token scope_token(const scope_state& state) noexcept {
    return state.stop_src.token();
}

bool scope_register_task(scope_state& state, std::shared_ptr<task_shared_base> task_shared) {
    std::scoped_lock lk(state.mtx);
    if (state.cancelled_all) {
        return true;
    }
    state.tasks.push_back(std::move(task_shared));
    return false;
}

void scope_cancel_all(scope_state& state) noexcept {
#if !MTHREAD_NO_EXCEPTIONS
    try {
#endif
        std::vector<std::shared_ptr<task_shared_base>> snapshot;
        {
            std::scoped_lock lk(state.mtx);
            state.cancelled_all = true;
            snapshot = state.tasks;
        }
        (void)state.stop_src.request_stop();
        for (const auto& t : snapshot) {
            if (t) {
                t->request_stop();
            }
        }
#if !MTHREAD_NO_EXCEPTIONS
    } catch (...) {
        std::abort();
    }
#endif
}

result<void> scope_join_and_finish(scope_state& state, bool cancel_first) noexcept {
    if (cancel_first) {
        scope_cancel_all(state);
    }
    for (std::size_t idx = 0;; ++idx) {
        std::shared_ptr<task_shared_base> t;
        {
            std::scoped_lock lk(state.mtx);
            if (idx >= state.tasks.size()) {
                break;
            }
            t = state.tasks[idx];
        }
        if (t) {
            std::unique_lock tlk(t->mtx);
            if (t->running_thread != std::this_thread::get_id()) {
                t->cv.wait(tlk, [&] { return is_final(t->state); });
            }
            if (t->owned_thread.joinable() && !t->owned_thread.is_current_thread()) {
                tlk.unlock();
                t->owned_thread.join();
            }
        }
    }

    std::scoped_lock lk(state.mtx);
    if (state.first_error.is_error()) {
        return fail(state.first_error);
    }
    return ok();
}

std::shared_ptr<pool_shared> create_pool_shared(std::size_t requested_threads, bool allow_partial,
                                                pool_options opts) {
    const std::size_t target = std::max<std::size_t>(1, requested_threads);
    auto shared = std::make_shared<pool_shared>(target, opts);
    std::size_t spawned = 0;
    {
        std::scoped_lock lk(shared->mtx);
        shared->threads.reserve(target);
        shared->worker_ids.reserve(target);
        for (std::size_t i = 0; i < target; ++i) {
            os::os_thread th;
            if (!th.start([shared, i]() noexcept { shared->worker_loop(i); })) {
                break;
            }
            shared->threads.push_back(std::move(th));
            ++spawned;
        }
        shared->spawned_count = spawned;

        if (!allow_partial && spawned < target) {
            // Fall through outside lock to shut down partial workers cleanly.
        } else if (spawned == 0) {
            shared->state = pool_state::closed;
            shared->atomic_state.value.store(pool_state::closed, std::memory_order_release);
            shared->init_error = errc::resource_exhausted;
        }
    }

    if (!allow_partial && spawned < target) {
        (void)shared->shutdown(shutdown_mode::immediate_stop);
        return nullptr;
    }
    return shared;
}

bool is_pool_open(const pool_shared& pool) noexcept {
    return pool.atomic_state.value.load(std::memory_order_acquire) == pool_state::open;
}

error pool_closed_error(pool_shared& pool) noexcept {
    std::scoped_lock lk(pool.mtx);
    return pool.closed_or_exhausted_error();
}

pool_state pool_snapshot_state(pool_shared& pool) noexcept {
    std::scoped_lock lk(pool.mtx);
    return pool.state;
}

std::size_t pool_thread_count(const pool_shared& pool) noexcept {
    return pool.spawned_count;
}

bool is_in_pool_worker(const pool_shared& pool) noexcept {
    return g_active_worker.pool == &pool;
}

result<void> can_start_pool_scope(pool_shared& pool) noexcept {
    std::scoped_lock lk(pool.mtx);
    if (pool.is_pool_thread_locked()) {
        return fail(errc::misuse);
    }
    if (pool.state != pool_state::open) {
        return fail(pool.closed_or_exhausted_error());
    }
    return ok();
}

result<void> shutdown_pool(pool_shared& pool, shutdown_mode mode) noexcept {
    return pool.shutdown(mode);
}

result<void> enqueue_ready(const std::shared_ptr<pool_shared>& pool, priority prio,
                           time_point enqueued_at, std::shared_ptr<task_shared_base> task_shared,
                           fn::unique_fn<bool() noexcept> run_once) {
    if (!pool) {
        return fail(errc::closed);
    }

    auto* item = new (std::nothrow) work_item{
        .prio = prio,
        .seq = pool->next_seq.value.fetch_add(1, std::memory_order_relaxed),
        .enqueued_at = enqueued_at,
        .shared = std::move(task_shared),
        .run_once = std::move(run_once),
        .repeat_interval = std::nullopt,
    };
    if (item == nullptr) {
        return fail(errc::resource_exhausted);
    }

    // Fast path: non-low submission from inside one of this pool's own workers uses the 3-hop LIFO
    // fast-slot (spilling any prior entry into the worker's Chase-Lev deque for stealing).
    if (prio != priority::low && g_active_worker.pool == pool.get() &&
        g_active_worker.index < pool->requested_count) {
        pool->queued_count.value.fetch_add(1, std::memory_order_acq_rel);
        if (pool->atomic_state.value.load(std::memory_order_acquire) != pool_state::open) {
            if (pool->queued_count.value.fetch_sub(1, std::memory_order_acq_rel) == 1 &&
                pool->shutdown_barrier_done.value.load(std::memory_order_acquire)) {
                pool->park_ec.notify(true);
            }
            delete item;
            return fail(pool_closed_error(*pool));
        }
        auto& slot = pool->workers[g_active_worker.index];
        if (slot.lifo_slot == nullptr) {
            slot.lifo_slot = item;
            return ok();
        }
        // Keep the higher-priority item in the LIFO fast-slot; spill the lower-priority one.
        work_item* existing = slot.lifo_slot;
        work_item* keep_in_lifo = item;
        work_item* spilled = existing;
        if (static_cast<int>(existing->prio) > static_cast<int>(item->prio)) {
            keep_in_lifo = existing;
            spilled = item;
        }
        slot.lifo_slot = keep_in_lifo;
        if (slot.deque.push(spilled)) {
            pool->park_ec.notify(false);
            return ok();
        }
        const std::size_t idx = pool->next_shard.value.fetch_add(1, std::memory_order_relaxed);
        pool->push_injection(spilled, idx);
        pool->park_ec.notify(false);
        return ok();
    }

    const std::size_t shard_idx =
        pool->next_shard.value.fetch_add(1, std::memory_order_relaxed) & pool->shard_mask;
    bool rejected = false;
    {
        auto& shard = pool->shards[shard_idx];
        std::scoped_lock slk(shard.mtx);
        pool->queued_count.value.fetch_add(1, std::memory_order_acq_rel);
        if (pool->atomic_state.value.load(std::memory_order_acquire) != pool_state::open) {
            if (pool->queued_count.value.fetch_sub(1, std::memory_order_acq_rel) == 1 &&
                pool->shutdown_barrier_done.value.load(std::memory_order_acquire)) {
                pool->park_ec.notify(true);
            }
            rejected = true;
        } else {
            shard.lanes[static_cast<std::size_t>(item->prio)].push_back(item);
            shard.count.fetch_add(1, std::memory_order_release);
        }
    }
    if (rejected) {
        delete item;
        return fail(pool_closed_error(*pool));
    }
    pool->park_ec.notify(false);
    return ok();
}

result<void> enqueue_scheduled(const std::shared_ptr<pool_shared>& pool, time_point run_at,
                               time_point enqueued_at,
                               std::shared_ptr<task_shared_base> task_shared,
                               fn::unique_fn<bool() noexcept> run_once) {
    if (!pool) {
        return fail(errc::closed);
    }
    auto* item = new (std::nothrow) work_item{
        .prio = priority::normal,
        .seq = 0,
        .enqueued_at = enqueued_at,
        .shared = std::move(task_shared),
        .run_once = std::move(run_once),
        .repeat_interval = std::nullopt,
    };
    if (item == nullptr) {
        return fail(errc::resource_exhausted);
    }

    error rejected{};
    {
        std::scoped_lock lk(pool->mtx);
        if (pool->state != pool_state::open) {
            rejected = pool->closed_or_exhausted_error();
        } else {
            const auto seq = pool->next_seq.value.fetch_add(1, std::memory_order_relaxed);
            item->seq = seq;
            pool->scheduled.push_back(scheduled_item{.run_at = run_at, .seq = seq, .item = item});
            std::ranges::push_heap(pool->scheduled, scheduled_min_heap_cmp{});
            pool->has_scheduled.value.store(true, std::memory_order_release);
        }
    }
    if (rejected.is_error()) {
        delete item;
        return fail(rejected);
    }
    pool->park_ec.notify(true);
    return ok();
}

result<void> enqueue_repeating(const std::shared_ptr<pool_shared>& pool, duration interval,
                               time_point enqueued_at,
                               std::shared_ptr<task_shared_base> task_shared,
                               fn::unique_fn<bool() noexcept> run_once) {
    if (!pool) {
        return fail(errc::closed);
    }
    auto* item = new (std::nothrow) work_item{
        .prio = priority::normal,
        .seq = 0,
        .enqueued_at = enqueued_at,
        .shared = std::move(task_shared),
        .run_once = std::move(run_once),
        .repeat_interval = interval,
    };
    if (item == nullptr) {
        return fail(errc::resource_exhausted);
    }

    if (interval <= duration::zero()) {
        item->seq = pool->next_seq.value.fetch_add(1, std::memory_order_relaxed);
        const std::size_t shard_idx =
            pool->next_shard.value.fetch_add(1, std::memory_order_relaxed) & pool->shard_mask;
        bool rejected = false;
        {
            auto& shard = pool->shards[shard_idx];
            std::scoped_lock slk(shard.mtx);
            pool->queued_count.value.fetch_add(1, std::memory_order_acq_rel);
            if (pool->atomic_state.value.load(std::memory_order_acquire) != pool_state::open) {
                pool->queued_count.value.fetch_sub(1, std::memory_order_acq_rel);
                rejected = true;
            } else {
                shard.lanes[static_cast<std::size_t>(item->prio)].push_back(item);
                shard.count.fetch_add(1, std::memory_order_release);
            }
        }
        if (rejected) {
            delete item;
            return fail(pool_closed_error(*pool));
        }
        pool->park_ec.notify(false);
        return ok();
    }

    error rejected{};
    {
        std::scoped_lock lk(pool->mtx);
        if (pool->state != pool_state::open) {
            rejected = pool->closed_or_exhausted_error();
        } else {
            const auto seq = pool->next_seq.value.fetch_add(1, std::memory_order_relaxed);
            item->seq = seq;
            const auto run_at = time::saturating_deadline(enqueued_at, interval);
            pool->scheduled.push_back(scheduled_item{.run_at = run_at, .seq = seq, .item = item});
            std::ranges::push_heap(pool->scheduled, scheduled_min_heap_cmp{});
            pool->has_scheduled.value.store(true, std::memory_order_release);
        }
    }
    if (rejected.is_error()) {
        delete item;
        return fail(rejected);
    }
    pool->park_ec.notify(true);
    return ok();
}

} // namespace mthread::exec
