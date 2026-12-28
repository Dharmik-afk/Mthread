module;
#include <mthread/macros.hpp>

#include "oneshot_ctrl.hpp"
#include "spsc_ring.hpp"

module mthread.sync;

import std;
import mthread.wait;

namespace mthread::abi {

int sync_abi_version() noexcept {
    return (MTHREAD_VERSION_MAJOR * 10000) + (MTHREAD_VERSION_MINOR * 100) + MTHREAD_VERSION_PATCH;
}

} // namespace mthread::abi

namespace mthread::sync {

struct lock_state {
    std::mutex mtx;
    std::condition_variable cv;
    bool held{false};
    std::thread::id owner{};
};

struct limit_state {
    std::mutex mtx;
    std::condition_variable cv;
    std::size_t free_slots{0};

    explicit limit_state(std::size_t n) noexcept : free_slots(n) {}
};

struct event_state {
    std::mutex mtx;
    std::condition_variable cv;
    bool is_set{false};
    std::uint64_t generation{0}; // counts set() calls
};

struct rw_lock_state {
    static constexpr std::size_t inline_reader_cap = 8;

    std::mutex mtx;
    std::condition_variable cv_readers;
    std::condition_variable cv_writers;
    bool writer_active{false};
    std::thread::id writer_owner{};
    std::size_t waiting_writers{0};
    std::array<std::thread::id, inline_reader_cap> inline_readers{};
    std::size_t inline_count{0};
    std::vector<std::thread::id> overflow_readers;
};

struct latch_state {
    std::mutex mtx;
    std::condition_variable cv;
    std::atomic<std::ptrdiff_t> counter{0};

    explicit latch_state(std::ptrdiff_t expected) noexcept : counter(expected) {}
};

struct barrier_state {
    std::mutex mtx;
    std::condition_variable cv;
    std::ptrdiff_t expected{0};
    std::ptrdiff_t remaining{0};
    std::uint64_t generation{0};

    explicit barrier_state(std::ptrdiff_t count) noexcept : expected(count), remaining(count) {}
};

std::size_t compute_shard_count() noexcept {
    const std::size_t hw = std::max<std::size_t>(1, std::thread::hardware_concurrency());
    return std::bit_ceil(std::clamp<std::size_t>(hw, 4, 64));
}

struct sharded_counter_state {
    std::size_t shard_count;
    std::size_t shard_mask;
    std::unique_ptr<cache_aligned<std::atomic<std::int64_t>>[]> shards;

    sharded_counter_state()
        : shard_count(compute_shard_count()), shard_mask(shard_count - 1),
          shards(std::make_unique<cache_aligned<std::atomic<std::int64_t>>[]>(shard_count)) {}
};

struct spsc_sync_state {
    spsc_ring_indices ring;
    cache_aligned<std::atomic<bool>> closed{false};
    cache_aligned<std::atomic<std::size_t>> waiters{0};
    std::mutex mtx;
    std::condition_variable cv_not_full;
    std::condition_variable cv_not_empty;

    explicit spsc_sync_state(std::size_t requested_capacity) noexcept : ring(requested_capacity) {}

    void notify_waiters(bool wake_all) noexcept {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (waiters.value.load(std::memory_order_relaxed) == 0) {
            return;
        }
        {
            std::scoped_lock lk(mtx);
        }
        if (wake_all) {
            cv_not_full.notify_all();
            cv_not_empty.notify_all();
        } else {
            cv_not_full.notify_one();
            cv_not_empty.notify_one();
        }
    }
};

struct oneshot_sync_state {
    oneshot_ctrl ctrl;
    cache_aligned<std::atomic<std::size_t>> waiters{0};
    std::mutex mtx;
    std::condition_variable cv;

    void notify_waiters() noexcept {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if (waiters.value.load(std::memory_order_relaxed) == 0) {
            return;
        }
        {
            std::scoped_lock lk(mtx);
        }
        cv.notify_all();
    }
};

[[nodiscard]] result<void> map_oneshot_op(oneshot_op op) noexcept {
    switch (op) {
    case oneshot_op::ok:
        return ok();
    case oneshot_op::would_block:
        return fail(errc::would_block);
    case oneshot_op::closed:
        return fail(errc::closed);
    }
    return fail(errc::misuse);
}

std::shared_ptr<spsc_sync_state> make_spsc_sync_state(std::size_t requested_capacity) {
    return std::make_shared<spsc_sync_state>(requested_capacity);
}

std::size_t spsc_ring_capacity(const spsc_sync_state& state) noexcept {
    return state.ring.ring_capacity();
}

std::size_t spsc_capacity(const spsc_sync_state& state) noexcept {
    return state.ring.capacity();
}

std::size_t spsc_approx_size(const spsc_sync_state& state) noexcept {
    return state.ring.approx_size();
}

bool spsc_is_closed(const spsc_sync_state& state) noexcept {
    return state.closed.value.load(std::memory_order_acquire);
}

void spsc_close(spsc_sync_state& state) noexcept {
    state.closed.value.store(true, std::memory_order_release);
    state.notify_waiters(true);
}

result<void> spsc_begin_push(spsc_sync_state& state, std::size_t& out_slot,
                             std::size_t& out_head) noexcept {
    if (state.closed.value.load(std::memory_order_acquire)) {
        return fail(errc::closed);
    }
    if (state.ring.try_begin_push(out_slot, out_head)) {
        return ok();
    }
    if (state.closed.value.load(std::memory_order_acquire)) {
        return fail(errc::closed);
    }
    return fail(errc::would_block);
}

void spsc_commit_push(spsc_sync_state& state, std::size_t head) noexcept {
    state.ring.commit_push(head);
    state.notify_waiters(false);
}

result<void> spsc_wait_push(spsc_sync_state& state, deadline d, const stop_token& tok,
                            std::size_t& out_slot, std::size_t& out_head) {
    // Hook constructed before locking mutex (strict lock ordering).
    auto hook = wait::make_wakeup_hook(tok, state.mtx, state.cv_not_full);
    state.waiters.value.fetch_add(1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    struct waiter_guard {
        std::atomic<std::size_t>& cnt;
        ~waiter_guard() noexcept { cnt.fetch_sub(1, std::memory_order_relaxed); }
    } wg{state.waiters.value};

    {
        std::unique_lock lk(state.mtx);
        bool ready = false;
        bool is_closed = false;
        auto waited = wait::wait_until(lk, state.cv_not_full, d, tok, [&] {
            if (state.closed.value.load(std::memory_order_acquire)) {
                is_closed = true;
                return true;
            }
            if (state.ring.try_begin_push(out_slot, out_head)) {
                ready = true;
                return true;
            }
            return false;
        });
        if (!waited) {
            return fail(waited.error());
        }
        if (is_closed) {
            return fail(errc::closed);
        }
        if (ready) {
            return ok();
        }
    }
    return fail(errc::would_block);
}

result<void> spsc_begin_pop(spsc_sync_state& state, std::size_t& out_slot,
                            std::size_t& out_tail) noexcept {
    if (state.ring.try_begin_pop(out_slot, out_tail)) {
        return ok();
    }
    if (state.closed.value.load(std::memory_order_acquire)) {
        // Re-check once after observing close so committed items always drain first.
        if (state.ring.try_begin_pop(out_slot, out_tail)) {
            return ok();
        }
        return fail(errc::closed);
    }
    return fail(errc::would_block);
}

void spsc_commit_pop(spsc_sync_state& state, std::size_t tail) noexcept {
    state.ring.commit_pop(tail);
    state.notify_waiters(false);
}

result<void> spsc_wait_pop(spsc_sync_state& state, deadline d, const stop_token& tok,
                           std::size_t& out_slot, std::size_t& out_tail) {
    auto hook = wait::make_wakeup_hook(tok, state.mtx, state.cv_not_empty);
    state.waiters.value.fetch_add(1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    struct waiter_guard {
        std::atomic<std::size_t>& cnt;
        ~waiter_guard() noexcept { cnt.fetch_sub(1, std::memory_order_relaxed); }
    } wg{state.waiters.value};

    {
        std::unique_lock lk(state.mtx);
        bool ready = false;
        bool is_closed = false;
        auto waited = wait::wait_until(lk, state.cv_not_empty, d, tok, [&] {
            if (state.ring.try_begin_pop(out_slot, out_tail)) {
                ready = true;
                return true;
            }
            if (state.closed.value.load(std::memory_order_acquire)) {
                if (state.ring.try_begin_pop(out_slot, out_tail)) {
                    ready = true;
                    return true;
                }
                is_closed = true;
                return true;
            }
            return false;
        });
        if (!waited) {
            return fail(waited.error());
        }
        if (ready) {
            return ok();
        }
        if (is_closed) {
            return fail(errc::closed);
        }
    }
    return fail(errc::would_block);
}

void spsc_drain_range(const spsc_sync_state& state, std::size_t& out_tail, std::size_t& out_head,
                      std::size_t& out_mask) noexcept {
    out_tail = state.ring.tail_relaxed();
    out_head = state.ring.head_relaxed();
    out_mask = state.ring.mask();
}

std::shared_ptr<oneshot_sync_state> make_oneshot_sync_state() {
    return std::make_shared<oneshot_sync_state>();
}

bool oneshot_is_closed(const oneshot_sync_state& state) noexcept {
    return state.ctrl.is_closed();
}

void oneshot_close(oneshot_sync_state& state) noexcept {
    state.ctrl.close();
    state.notify_waiters();
}

result<void> oneshot_try_begin_put(oneshot_sync_state& state) noexcept {
    return map_oneshot_op(state.ctrl.try_begin_put());
}

void oneshot_commit_put(oneshot_sync_state& state) noexcept {
    state.ctrl.commit_put();
    state.notify_waiters();
}

result<void> oneshot_try_begin_take(oneshot_sync_state& state) noexcept {
    return map_oneshot_op(state.ctrl.try_begin_take());
}

result<void> oneshot_wait_take(oneshot_sync_state& state, deadline d, const stop_token& tok) {
    auto hook = wait::make_wakeup_hook(tok, state.mtx, state.cv);
    state.waiters.value.fetch_add(1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    struct waiter_guard {
        std::atomic<std::size_t>& cnt;
        ~waiter_guard() noexcept { cnt.fetch_sub(1, std::memory_order_relaxed); }
    } wg{state.waiters.value};

    {
        std::unique_lock lk(state.mtx);
        oneshot_op outcome = oneshot_op::would_block;
        auto waited = wait::wait_until(lk, state.cv, d, tok, [&] {
            outcome = state.ctrl.try_begin_take();
            return outcome != oneshot_op::would_block;
        });
        if (!waited) {
            return fail(waited.error());
        }
        return map_oneshot_op(outcome);
    }
}

[[nodiscard]] bool has_readers_locked(const rw_lock_state& state) noexcept {
    return state.inline_count > 0 || !state.overflow_readers.empty();
}

void add_reader_locked(rw_lock_state& state, std::thread::id owner) {
    if (state.inline_count < rw_lock_state::inline_reader_cap) {
        state.inline_readers[state.inline_count++] = owner;
    } else {
        state.overflow_readers.push_back(owner);
    }
}

void remove_reader_locked(rw_lock_state& state, std::thread::id owner) noexcept {
    for (std::size_t i = 0; i < state.inline_count; ++i) {
        if (state.inline_readers[i] == owner) {
            if (!state.overflow_readers.empty()) {
                state.inline_readers[i] = state.overflow_readers.back();
                state.overflow_readers.pop_back();
            } else {
                state.inline_readers[i] = state.inline_readers[--state.inline_count];
                state.inline_readers[state.inline_count] = {};
            }
            return;
        }
    }
    auto it = std::ranges::find(state.overflow_readers, owner);
    MTHREAD_REQUIRE(it != state.overflow_readers.end());
    *it = state.overflow_readers.back();
    state.overflow_readers.pop_back();
}

bool has_rw_owner_locked(const rw_lock_state& state, std::thread::id me) noexcept {
    if (state.writer_active && state.writer_owner == me) {
        return true;
    }
    for (std::size_t i = 0; i < state.inline_count; ++i) {
        if (state.inline_readers[i] == me) {
            return true;
        }
    }
    return std::ranges::find(state.overflow_readers, me) != state.overflow_readers.end();
}

std::size_t current_shard_index(std::size_t shard_mask) noexcept {
    static std::atomic<std::size_t> next_idx{0};
    thread_local const std::size_t raw_idx = next_idx.fetch_add(1, std::memory_order_relaxed);
    return raw_idx & shard_mask;
}

bool decrement_latch_counter(latch_state& state, std::ptrdiff_t n) noexcept {
    MTHREAD_REQUIRE(n >= 0);
    std::ptrdiff_t cur = state.counter.load(std::memory_order_acquire);
    for (;;) {
        MTHREAD_REQUIRE(n <= cur);
        if (n == 0) {
            return false;
        }
        if (state.counter.compare_exchange_weak(cur, cur - n, std::memory_order_acq_rel,
                                                std::memory_order_acquire)) {
            if (cur == n) {
                // Synchronize with await_in predicate check before notify_all().
                {
                    std::scoped_lock lk(state.mtx);
                }
                state.cv.notify_all();
                return true;
            }
            return false;
        }
    }
}

void signal_event_state(event_state& state) noexcept {
    {
        std::scoped_lock lk(state.mtx);
        state.is_set = true;
        ++state.generation;
    }
    state.cv.notify_all();
}

void release_lock_state(const std::shared_ptr<lock_state>& state) noexcept {
    if (!state) {
        return;
    }
    {
        std::scoped_lock lk(state->mtx);
        state->held = false;
        state->owner = {};
    }
    state->cv.notify_one();
}

void release_limit_state(const std::shared_ptr<limit_state>& state) noexcept {
    if (!state) {
        return;
    }
    {
        std::scoped_lock lk(state->mtx);
        ++state->free_slots;
    }
    state->cv.notify_one();
}

void release_write_lock_state(const std::shared_ptr<rw_lock_state>& state) noexcept {
    if (!state) {
        return;
    }
    bool wake_writer = false;
    {
        std::scoped_lock lk(state->mtx);
        state->writer_active = false;
        state->writer_owner = {};
        wake_writer = state->waiting_writers > 0;
    }
    if (wake_writer) {
        state->cv_writers.notify_one();
    } else {
        state->cv_readers.notify_all();
    }
}

void release_read_lock_state(const std::shared_ptr<rw_lock_state>& state,
                             std::thread::id owner) noexcept {
    if (!state) {
        return;
    }
    bool wake_writer = false;
    {
        std::scoped_lock lk(state->mtx);
        remove_reader_locked(*state, owner);
        wake_writer = !has_readers_locked(*state) && state->waiting_writers > 0;
    }
    if (wake_writer) {
        state->cv_writers.notify_one();
    }
}

} // namespace mthread::sync

namespace mthread {

lock::lock() : state_(std::make_shared<sync::lock_state>()) {}

lock_guard lock::hold() {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    {
        std::unique_lock lk(s->mtx);
        const auto me = std::this_thread::get_id();
        MTHREAD_REQUIRE(!(s->held && s->owner == me));
        s->cv.wait(lk, [&] { return !s->held; });
        s->held = true;
        s->owner = me;
    }
    return lock_guard{std::move(s)};
}

result<lock_guard> lock::hold_in(deadline d, const stop_token& st) {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    auto hook = wait::make_wakeup_hook(st, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        const auto me = std::this_thread::get_id();
        if (s->held && s->owner == me) {
            return fail(errc::misuse);
        }
        auto waited = wait::wait_until(lk, s->cv, d, st, [&] { return !s->held; });
        if (!waited) {
            return fail(waited.error());
        }
        s->held = true;
        s->owner = me;
    }
    return ok(lock_guard{std::move(s)});
}

std::optional<lock_guard> lock::try_hold() {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    {
        std::scoped_lock lk(s->mtx);
        if (s->held) {
            return std::nullopt;
        }
        s->held = true;
        s->owner = std::this_thread::get_id();
    }
    return lock_guard{std::move(s)};
}

limit::limit(std::size_t slots) {
    MTHREAD_REQUIRE(slots > 0);
    state_ = std::make_shared<sync::limit_state>(slots);
}

result<limit> limit::create(std::size_t slots) {
    if (slots == 0) {
        return fail(errc::invalid_argument);
    }
    return ok(limit{std::make_shared<sync::limit_state>(slots)});
}

limit_guard limit::hold() {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    {
        std::unique_lock lk(s->mtx);
        s->cv.wait(lk, [&] { return s->free_slots > 0; });
        --s->free_slots;
    }
    return limit_guard{std::move(s)};
}

result<limit_guard> limit::hold_in(deadline d, const stop_token& st) {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    auto hook = wait::make_wakeup_hook(st, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        auto waited = wait::wait_until(lk, s->cv, d, st, [&] { return s->free_slots > 0; });
        if (!waited) {
            return fail(waited.error());
        }
        --s->free_slots;
    }
    return ok(limit_guard{std::move(s)});
}

std::optional<limit_guard> limit::try_hold() {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    {
        std::scoped_lock lk(s->mtx);
        if (s->free_slots == 0) {
            return std::nullopt;
        }
        --s->free_slots;
    }
    return limit_guard{std::move(s)};
}

event::event() : state_(std::make_shared<sync::event_state>()) {}

void event::set() noexcept {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    sync::signal_event_state(*s);
}

stop_hook notify_on_stop(const stop_token& tok, event& ev) {
    MTHREAD_REQUIRE(ev.state_ != nullptr);
    std::weak_ptr<sync::event_state> weak = ev.state_;
    return tok.on_request_weak(std::move(weak), [](sync::event_state& state) noexcept {
        sync::signal_event_state(state);
    });
}

void event::reset() noexcept {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    std::scoped_lock lk(s->mtx);
    s->is_set = false;
}

bool event::is_set() const noexcept {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    std::scoped_lock lk(s->mtx);
    return s->is_set;
}

result<void> event::await_in(deadline d, const stop_token& st) {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    auto hook = wait::make_wakeup_hook(st, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        const auto start = s->generation;
        return wait::wait_until(lk, s->cv, d, st,
                                [&] { return s->is_set || s->generation != start; });
    }
}

rw_lock::rw_lock() : state_(std::make_shared<sync::rw_lock_state>()) {}

write_guard rw_lock::hold() {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    {
        std::unique_lock lk(s->mtx);
        const auto me = std::this_thread::get_id();
        MTHREAD_REQUIRE(!sync::has_rw_owner_locked(*s, me));
        ++s->waiting_writers;
        s->cv_writers.wait(lk, [&] { return !s->writer_active && !sync::has_readers_locked(*s); });
        --s->waiting_writers;
        s->writer_active = true;
        s->writer_owner = me;
    }
    return write_guard{std::move(s)};
}

result<write_guard> rw_lock::hold_in(deadline d, const stop_token& tok) {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    auto hook = wait::make_wakeup_hook(tok, s->mtx, s->cv_writers);
    {
        std::unique_lock lk(s->mtx);
        const auto me = std::this_thread::get_id();
        if (sync::has_rw_owner_locked(*s, me)) {
            return fail(errc::misuse);
        }
        ++s->waiting_writers;
        auto waited = wait::wait_until(lk, s->cv_writers, d, tok, [&] {
            return !s->writer_active && !sync::has_readers_locked(*s);
        });
        --s->waiting_writers;
        if (!waited) {
            const bool wake_writer =
                !s->writer_active && !sync::has_readers_locked(*s) && s->waiting_writers > 0;
            const bool wake_readers = !s->writer_active && s->waiting_writers == 0;
            lk.unlock();
            if (wake_writer) {
                s->cv_writers.notify_one();
            } else if (wake_readers) {
                s->cv_readers.notify_all();
            }
            return fail(waited.error());
        }
        s->writer_active = true;
        s->writer_owner = me;
    }
    return ok(write_guard{std::move(s)});
}

std::optional<write_guard> rw_lock::try_hold() {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    {
        std::scoped_lock lk(s->mtx);
        if (s->writer_active || sync::has_readers_locked(*s)) {
            return std::nullopt;
        }
        s->writer_active = true;
        s->writer_owner = std::this_thread::get_id();
    }
    return write_guard{std::move(s)};
}

read_guard rw_lock::hold_shared() {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    std::thread::id me{};
    {
        std::unique_lock lk(s->mtx);
        me = std::this_thread::get_id();
        MTHREAD_REQUIRE(!sync::has_rw_owner_locked(*s, me));
        s->cv_readers.wait(lk, [&] { return !s->writer_active && s->waiting_writers == 0; });
        sync::add_reader_locked(*s, me);
    }
    return read_guard{std::move(s), me};
}

result<read_guard> rw_lock::hold_shared_in(deadline d, const stop_token& tok) {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    std::thread::id me{};
    auto hook = wait::make_wakeup_hook(tok, s->mtx, s->cv_readers);
    {
        std::unique_lock lk(s->mtx);
        me = std::this_thread::get_id();
        if (sync::has_rw_owner_locked(*s, me)) {
            return fail(errc::misuse);
        }
        auto waited = wait::wait_until(lk, s->cv_readers, d, tok, [&] {
            return !s->writer_active && s->waiting_writers == 0;
        });
        if (!waited) {
            return fail(waited.error());
        }
        sync::add_reader_locked(*s, me);
    }
    return ok(read_guard{std::move(s), me});
}

std::optional<read_guard> rw_lock::try_hold_shared() {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    std::thread::id me{};
    {
        std::scoped_lock lk(s->mtx);
        me = std::this_thread::get_id();
        if (s->writer_active || s->waiting_writers > 0 || sync::has_rw_owner_locked(*s, me)) {
            return std::nullopt;
        }
        sync::add_reader_locked(*s, me);
    }
    return read_guard{std::move(s), me};
}

latch::latch(std::ptrdiff_t expected) {
    MTHREAD_REQUIRE(expected >= 0);
    state_ = std::make_shared<sync::latch_state>(expected);
}

result<latch> latch::create(std::ptrdiff_t expected) {
    if (expected < 0) {
        return fail(errc::invalid_argument);
    }
    return ok(latch{std::make_shared<sync::latch_state>(expected)});
}

void latch::count_down(std::ptrdiff_t n) noexcept {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    (void)sync::decrement_latch_counter(*s, n);
}

bool latch::is_ready() const noexcept {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    return s->counter.load(std::memory_order_acquire) == 0;
}

result<void> latch::await_in(deadline d, const stop_token& tok) {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    if (s->counter.load(std::memory_order_acquire) == 0) {
        return ok();
    }
    auto hook = wait::make_wakeup_hook(tok, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        return wait::wait_until(lk, s->cv, d, tok,
                                [&] { return s->counter.load(std::memory_order_relaxed) == 0; });
    }
}

result<void> latch::arrive_and_await_in(deadline d, std::ptrdiff_t n, const stop_token& tok) {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    if (sync::decrement_latch_counter(*s, n)) {
        return ok();
    }
    return await_in(d, tok);
}

barrier::barrier(std::ptrdiff_t expected) {
    MTHREAD_REQUIRE(expected > 0);
    state_ = std::make_shared<sync::barrier_state>(expected);
}

result<barrier> barrier::create(std::ptrdiff_t expected) {
    if (expected <= 0) {
        return fail(errc::invalid_argument);
    }
    return ok(barrier{std::make_shared<sync::barrier_state>(expected)});
}

void barrier::arrive_and_drop() noexcept {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    bool notify = false;
    {
        std::scoped_lock lk(s->mtx);
        MTHREAD_REQUIRE(s->expected > 0 && s->remaining > 0);
        --s->expected;
        --s->remaining;
        if (s->remaining == 0) {
            if (s->expected > 0) {
                s->remaining = s->expected;
            }
            ++s->generation;
            notify = true;
        }
    }
    if (notify) {
        s->cv.notify_all();
    }
}

result<void> barrier::arrive_and_await_in(deadline d, const stop_token& tok) {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    auto hook = wait::make_wakeup_hook(tok, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        MTHREAD_REQUIRE(s->expected > 0);
        const auto my_gen = s->generation;
        --s->remaining;
        if (s->remaining == 0) {
            s->remaining = s->expected;
            ++s->generation;
            lk.unlock();
            s->cv.notify_all();
            return ok();
        }
        auto waited = wait::wait_until(lk, s->cv, d, tok, [&] { return s->generation != my_gen; });
        if (!waited) {
            MTHREAD_REQUIRE(s->generation == my_gen);
            ++s->remaining;
            return fail(waited.error());
        }
    }
    return ok();
}

sharded_counter::sharded_counter() : state_(std::make_shared<sync::sharded_counter_state>()) {}

void sharded_counter::add(std::int64_t delta) noexcept {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    s->shards[sync::current_shard_index(s->shard_mask)].value.fetch_add(delta,
                                                                        std::memory_order_relaxed);
}

std::int64_t sharded_counter::load() const noexcept {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < s->shard_count; ++i) {
        total += static_cast<std::uint64_t>(s->shards[i].value.load(std::memory_order_relaxed));
    }
    return static_cast<std::int64_t>(total);
}

std::int64_t sharded_counter::take() noexcept {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < s->shard_count; ++i) {
        total +=
            static_cast<std::uint64_t>(s->shards[i].value.exchange(0, std::memory_order_relaxed));
    }
    return static_cast<std::int64_t>(total);
}

} // namespace mthread
