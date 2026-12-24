module;
#include <mthread/macros.hpp>

module mthread.exec;

import std;

namespace mthread::exec::detail {

namespace {

struct work_item {
    priority prio{priority::normal};
    std::uint64_t seq{0};
    time_point enqueued_at{};
    std::shared_ptr<task_shared_base> shared;
    core::detail::unique_fn<bool() noexcept> run_once;
    std::optional<duration> repeat_interval{};
};

struct scheduled_item {
    time_point run_at{};
    std::uint64_t seq{0};
    work_item item;
};

struct scheduled_min_heap_cmp {
    [[nodiscard]] bool operator()(const scheduled_item& a, const scheduled_item& b) const noexcept {
        return a.run_at > b.run_at || (a.run_at == b.run_at && a.seq > b.seq);
    }
};

} // namespace

struct scope_state {
    std::mutex mtx;
    stop_source stop_src{};
    bool cancelled_all{false};
    error first_error{};
    std::shared_ptr<pool_shared> pool{};
    std::vector<std::shared_ptr<task_shared_base>> tasks{};
};

struct pool_shared {
    // Aging thresholds: promote low->normal after 100ms, normal->high after 250ms.
    static constexpr duration age_step_1 = std::chrono::milliseconds(100);
    static constexpr duration age_step_2 = std::chrono::milliseconds(250);

    std::mutex mtx;
    std::condition_variable cv;
    std::atomic<pool_state> atomic_state{pool_state::open};
    pool_state state{pool_state::open};
    error init_error{};
    std::size_t spawned_count{0};
    bool stop_mode{false};
    bool joiner_active{false};
    std::uint64_t next_seq{1};

    std::vector<work_item> ready;
    std::vector<scheduled_item> scheduled;
    std::vector<std::shared_ptr<task_shared_base>> running_tasks;
    std::vector<os_thread> threads;
    std::vector<std::thread::id> worker_ids;

    [[nodiscard]] error closed_or_exhausted_error() const noexcept {
        return init_error.is_error() ? init_error : error{errc::closed};
    }

    [[nodiscard]] bool is_pool_thread_locked() const noexcept {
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

    void promote_due_scheduled_locked(time_point now, std::vector<work_item>& discarded) {
        while (!scheduled.empty() && scheduled.front().run_at <= now) {
            std::ranges::pop_heap(scheduled, scheduled_min_heap_cmp{});
            auto w = std::move(scheduled.back().item);
            scheduled.pop_back();

            bool keep = false;
            {
                std::scoped_lock tlk(w.shared->mtx);
                if (w.shared->state == task_state::pending &&
                    !w.shared->stop_src.stop_requested()) {
                    keep = true;
                }
            }
            if (keep) {
                w.enqueued_at = now;
                ready.push_back(std::move(w));
            } else {
                discarded.push_back(std::move(w));
            }
        }
    }

    std::optional<work_item> pop_best_ready_locked(time_point now) {
        if (ready.empty()) {
            return std::nullopt;
        }
        auto best = ready.begin();
        int best_prio = effective_priority(*best, now);
        for (auto it = std::next(ready.begin()); it != ready.end(); ++it) {
            const int p = effective_priority(*it, now);
            if (p > best_prio || (p == best_prio && it->seq < best->seq)) {
                best = it;
                best_prio = p;
            }
        }
        work_item out = std::move(*best);
        if (best != std::prev(ready.end())) {
            *best = std::move(ready.back());
        }
        ready.pop_back();
        return out;
    }

    [[nodiscard]] std::optional<time_point> earliest_scheduled_locked() const noexcept {
        if (scheduled.empty()) {
            return std::nullopt;
        }
        return scheduled.front().run_at;
    }

    void worker_loop() noexcept {
#if !MTHREAD_NO_EXCEPTIONS
        try {
#endif
            {
                std::scoped_lock lk(mtx);
                worker_ids.push_back(std::this_thread::get_id());
            }

            std::vector<work_item> discarded;
            for (;;) {
                std::optional<work_item> current;
                {
                    std::unique_lock lk(mtx);
                    for (;;) {
                        const auto now = clock::now();
                        promote_due_scheduled_locked(now, discarded);
                        if (!discarded.empty()) {
                            // Drop discarded user closures outside pool mutex.
                            lk.unlock();
                            discarded.clear();
                            lk.lock();
                            continue;
                        }

                        if (stop_mode) {
                            return;
                        }
                        current = pop_best_ready_locked(now);
                        if (current) {
                            running_tasks.push_back(current->shared);
                            break;
                        }
                        if (state != pool_state::open && scheduled.empty()) {
                            return;
                        }
                        if (const auto next_due = earliest_scheduled_locked()) {
                            const auto capped_due = core::detail::saturating_deadline(
                                now, std::min(*next_due - now, duration{std::chrono::hours{24}}));
                            cv.wait_until(lk, capped_due);
                        } else {
                            cv.wait(lk);
                        }
                    }
                }

                bool should_run = false;
                {
                    std::scoped_lock tlk(current->shared->mtx);
                    if (current->shared->state == task_state::pending &&
                        !current->shared->stop_src.stop_requested()) {
                        current->shared->state = task_state::running;
                        current->shared->running_thread = std::this_thread::get_id();
                        should_run = true;
                    } else if (!is_final(current->shared->state)) {
                        current->shared->state = task_state::cancelled;
                        current->shared->err = errc::cancelled;
                        current->shared->cv.notify_all();
                    }
                }

                const bool keep_repeating = should_run ? current->run_once() : false;
                if (!keep_repeating) {
                    current->run_once.reset();
                }

                {
                    std::scoped_lock lk(mtx);
                    std::erase(running_tasks, current->shared);

                    if (current->repeat_interval) {
                        bool reschedule = false;
                        {
                            std::scoped_lock tlk(current->shared->mtx);
                            if (keep_repeating && state == pool_state::open && !stop_mode &&
                                !current->shared->stop_src.stop_requested() &&
                                current->shared->state == task_state::running) {
                                current->shared->running_thread = {};
                                current->shared->state = task_state::pending;
                                reschedule = true;
                            } else if (!is_final(current->shared->state)) {
                                current->shared->running_thread = {};
                                current->shared->state = task_state::cancelled;
                                current->shared->err = errc::cancelled;
                                current->shared->cv.notify_all();
                            }
                        }
                        if (reschedule) {
                            const auto next_time = core::detail::saturating_deadline(
                                clock::now(), *current->repeat_interval);
                            const auto seq = next_seq++;
                            current->seq = seq;
                            scheduled.push_back(scheduled_item{
                                .run_at = next_time, .seq = seq, .item = std::move(*current)});
                            std::ranges::push_heap(scheduled, scheduled_min_heap_cmp{});
                            cv.notify_all();
                        }
                    }
                }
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
            std::vector<os_thread> to_join;
            std::vector<work_item> cancelled_ready;
            std::vector<scheduled_item> cancelled_scheduled;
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
                    atomic_state.store(pool_state::closing, std::memory_order_release);
                }

                if (immediate_stop && !stop_mode) {
                    stop_mode = true;
                    cancelled_ready = std::move(ready);
                    ready.clear();
                    for (const auto& r : running_tasks) {
                        to_cancel.push_back(r);
                    }
                }

                if (!immediate_stop) {
                    // Queued repeating tasks must not start another run after close().
                    for (const auto& w : ready) {
                        if (w.repeat_interval) {
                            to_cancel.push_back(w.shared);
                        }
                    }
                    for (const auto& r : running_tasks) {
                        if (r->is_repeating) {
                            to_cancel.push_back(r);
                        }
                    }
                }

                if (!scheduled.empty()) {
                    cancelled_scheduled = std::move(scheduled);
                    scheduled.clear();
                }

                if (!worker_stop_only && !joiner_active) {
                    joiner_active = true;
                    should_join = true;
                    to_join = std::move(threads);
                    threads.clear();
                }

                if (!should_join && !worker_stop_only) {
                    lk.unlock();
                    for (const auto& w : cancelled_ready) {
                        w.shared->request_stop();
                    }
                    cancelled_ready.clear();
                    for (const auto& s : cancelled_scheduled) {
                        s.item.shared->request_stop();
                    }
                    cancelled_scheduled.clear();
                    for (const auto& t : to_cancel) {
                        t->request_stop();
                    }
                    cv.notify_all();
                    lk.lock();
                    cv.wait(lk, [&] { return state == pool_state::closed; });
                    return ok();
                }
            }

            // Cancel tasks and destroy dropped work_items outside pool mutex.
            for (const auto& w : cancelled_ready) {
                w.shared->request_stop();
            }
            cancelled_ready.clear();

            for (const auto& s : cancelled_scheduled) {
                s.item.shared->request_stop();
            }
            cancelled_scheduled.clear();

            for (const auto& t : to_cancel) {
                t->request_stop();
            }
            cv.notify_all();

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
                {
                    std::scoped_lock lk(mtx);
                    state = pool_state::closed;
                    atomic_state.store(pool_state::closed, std::memory_order_release);
                }
                cv.notify_all();
            }
            return ok();
#if !MTHREAD_NO_EXCEPTIONS
        } catch (...) {
            std::abort();
        }
#endif
    }
};

int exec_abi_version() noexcept {
    return (MTHREAD_VERSION_MAJOR * 10000) + (MTHREAD_VERSION_MINOR * 100) + MTHREAD_VERSION_PATCH;
}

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

void task_shared_base::request_stop() noexcept {
    {
        std::scoped_lock lk(mtx);
        if (is_final(state)) {
            return;
        }
        if (state == task_state::pending) {
            state = task_state::cancelled;
            err = errc::cancelled;
        }
    }
    stop_src.request_stop();
    cv.notify_all();
}

void task_shared_base::stop_and_wait_on_release() noexcept {
    request_stop();
    std::unique_lock lk(mtx);
    if (running_thread == std::this_thread::get_id()) {
        return;
    }
    cv.wait(lk, [&] { return is_final(state); });
    if (owned_thread.joinable() && !owned_thread.is_current_thread()) {
        lk.unlock();
        owned_thread.join();
    }
}

void task_shared_base::finish_void() noexcept {
    {
        std::scoped_lock lk(mtx);
        state = task_state::completed;
        running_thread = {};
    }
    cv.notify_all();
}

void task_shared_base::finish_error(error e) noexcept {
    {
        std::scoped_lock lk(mtx);
        err = e;
        state = (e == errc::cancelled) ? task_state::cancelled : task_state::failed;
        running_thread = {};
    }
    cv.notify_all();
    if (e.is_error() && e != errc::cancelled) {
        if (auto sc = scope_ref.lock()) {
            record_scope_error(*sc, e);
        }
    }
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
    state.tasks.push_back(std::move(task_shared));
    return state.cancelled_all;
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

std::shared_ptr<pool_shared> create_pool_shared(std::size_t requested_threads, bool allow_partial) {
    auto shared = std::make_shared<pool_shared>();
    std::size_t spawned = 0;
    {
        std::scoped_lock lk(shared->mtx);
        shared->threads.reserve(requested_threads);
        shared->worker_ids.reserve(requested_threads);
        for (std::size_t i = 0; i < requested_threads; ++i) {
            os_thread th;
            if (!th.start([shared]() noexcept { shared->worker_loop(); })) {
                break;
            }
            shared->threads.push_back(std::move(th));
            ++spawned;
        }
        shared->spawned_count = spawned;

        if (!allow_partial && spawned < requested_threads) {
            // Fall through outside lock to shut down partial workers cleanly.
        } else if (spawned == 0) {
            shared->state = pool_state::closed;
            shared->atomic_state.store(pool_state::closed, std::memory_order_release);
            shared->init_error = errc::resource_exhausted;
        }
    }

    if (!allow_partial && spawned < requested_threads) {
        (void)shared->shutdown(shutdown_mode::immediate_stop);
        return nullptr;
    }
    return shared;
}

bool is_pool_open(const pool_shared& pool) noexcept {
    return pool.atomic_state.load(std::memory_order_acquire) == pool_state::open;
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
                           core::detail::unique_fn<bool() noexcept> run_once) {
    if (!pool) {
        return fail(errc::closed);
    }
    work_item item{
        .prio = prio,
        .seq = 0,
        .enqueued_at = enqueued_at,
        .shared = std::move(task_shared),
        .run_once = std::move(run_once),
        .repeat_interval = std::nullopt,
    };

    {
        std::scoped_lock lk(pool->mtx);
        if (pool->state != pool_state::open) {
            return fail(pool->closed_or_exhausted_error());
        }
        item.seq = pool->next_seq++;
        pool->ready.push_back(std::move(item));
    }
    pool->cv.notify_one();
    return ok();
}

result<void> enqueue_scheduled(const std::shared_ptr<pool_shared>& pool, time_point run_at,
                               time_point enqueued_at,
                               std::shared_ptr<task_shared_base> task_shared,
                               core::detail::unique_fn<bool() noexcept> run_once) {
    if (!pool) {
        return fail(errc::closed);
    }
    work_item item{
        .prio = priority::normal,
        .seq = 0,
        .enqueued_at = enqueued_at,
        .shared = std::move(task_shared),
        .run_once = std::move(run_once),
        .repeat_interval = std::nullopt,
    };

    {
        std::scoped_lock lk(pool->mtx);
        if (pool->state != pool_state::open) {
            return fail(pool->closed_or_exhausted_error());
        }
        const auto seq = pool->next_seq++;
        item.seq = seq;
        pool->scheduled.push_back(
            scheduled_item{.run_at = run_at, .seq = seq, .item = std::move(item)});
        std::ranges::push_heap(pool->scheduled, scheduled_min_heap_cmp{});
    }
    pool->cv.notify_all();
    return ok();
}

result<void> enqueue_repeating(const std::shared_ptr<pool_shared>& pool, duration interval,
                               time_point enqueued_at,
                               std::shared_ptr<task_shared_base> task_shared,
                               core::detail::unique_fn<bool() noexcept> run_once) {
    if (!pool) {
        return fail(errc::closed);
    }
    work_item item{
        .prio = priority::normal,
        .seq = 0,
        .enqueued_at = enqueued_at,
        .shared = std::move(task_shared),
        .run_once = std::move(run_once),
        .repeat_interval = interval,
    };

    {
        std::scoped_lock lk(pool->mtx);
        if (pool->state != pool_state::open) {
            return fail(pool->closed_or_exhausted_error());
        }
        const auto seq = pool->next_seq++;
        item.seq = seq;
        if (interval <= duration::zero()) {
            pool->ready.push_back(std::move(item));
            pool->cv.notify_one();
            return ok();
        }
        const auto run_at = core::detail::saturating_deadline(enqueued_at, interval);
        pool->scheduled.push_back(
            scheduled_item{.run_at = run_at, .seq = seq, .item = std::move(item)});
        std::ranges::push_heap(pool->scheduled, scheduled_min_heap_cmp{});
    }
    pool->cv.notify_all();
    return ok();
}

} // namespace mthread::exec::detail
