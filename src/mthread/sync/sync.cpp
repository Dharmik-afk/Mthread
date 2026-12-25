module;
#include <mthread/macros.hpp>

module mthread.sync;

import std;

namespace mthread::sync::detail {

int sync_abi_version() noexcept {
    return (MTHREAD_VERSION_MAJOR * 10000) + (MTHREAD_VERSION_MINOR * 100) + MTHREAD_VERSION_PATCH;
}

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
    std::mutex mtx;
    std::condition_variable cv_readers;
    std::condition_variable cv_writers;
    bool writer_active{false};
    std::thread::id writer_owner{};
    std::size_t waiting_writers{0};
    std::vector<std::thread::id> active_readers;
};

struct latch_state {
    std::mutex mtx;
    std::condition_variable cv;
    std::ptrdiff_t counter{0};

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

inline constexpr std::size_t sharded_counter_shards = 64;

struct sharded_counter_state {
    std::array<cache_aligned<std::atomic<std::int64_t>>, sharded_counter_shards> shards{};
};

bool has_rw_owner_locked(const rw_lock_state& state, std::thread::id me) noexcept {
    if (state.writer_active && state.writer_owner == me) {
        return true;
    }
    return std::ranges::find(state.active_readers, me) != state.active_readers.end();
}

std::size_t current_shard_index() noexcept {
    static std::atomic<std::size_t> next_idx{0};
    thread_local const std::size_t idx =
        next_idx.fetch_add(1, std::memory_order_relaxed) & (sharded_counter_shards - 1);
    return idx;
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
        auto it = std::ranges::find(state->active_readers, owner);
        MTHREAD_REQUIRE(it != state->active_readers.end());
        *it = state->active_readers.back();
        state->active_readers.pop_back();
        wake_writer = state->active_readers.empty() && state->waiting_writers > 0;
    }
    if (wake_writer) {
        state->cv_writers.notify_one();
    }
}

} // namespace mthread::sync::detail

namespace mthread {

lock::lock() : state_(std::make_shared<sync::detail::lock_state>()) {}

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
    auto hook = core::detail::make_wakeup_hook(st, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        const auto me = std::this_thread::get_id();
        if (s->held && s->owner == me) {
            return fail(errc::misuse);
        }
        auto waited = core::detail::wait_until(lk, s->cv, d, st, [&] { return !s->held; });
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
    state_ = std::make_shared<sync::detail::limit_state>(slots);
}

result<limit> limit::create(std::size_t slots) {
    if (slots == 0) {
        return fail(errc::invalid_argument);
    }
    return ok(limit{std::make_shared<sync::detail::limit_state>(slots)});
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
    auto hook = core::detail::make_wakeup_hook(st, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        auto waited = core::detail::wait_until(lk, s->cv, d, st, [&] { return s->free_slots > 0; });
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

event::event() : state_(std::make_shared<sync::detail::event_state>()) {}

void event::set() noexcept {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    {
        std::scoped_lock lk(s->mtx);
        s->is_set = true;
        ++s->generation;
    }
    s->cv.notify_all();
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
    auto hook = core::detail::make_wakeup_hook(st, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        const auto start = s->generation;
        return core::detail::wait_until(lk, s->cv, d, st,
                                        [&] { return s->is_set || s->generation != start; });
    }
}

rw_lock::rw_lock() : state_(std::make_shared<sync::detail::rw_lock_state>()) {}

write_guard rw_lock::hold() {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    {
        std::unique_lock lk(s->mtx);
        const auto me = std::this_thread::get_id();
        MTHREAD_REQUIRE(!sync::detail::has_rw_owner_locked(*s, me));
        ++s->waiting_writers;
        s->cv_writers.wait(lk, [&] { return !s->writer_active && s->active_readers.empty(); });
        --s->waiting_writers;
        s->writer_active = true;
        s->writer_owner = me;
    }
    return write_guard{std::move(s)};
}

result<write_guard> rw_lock::hold_in(deadline d, const stop_token& tok) {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    auto hook = core::detail::make_wakeup_hook(tok, s->mtx, s->cv_writers);
    {
        std::unique_lock lk(s->mtx);
        const auto me = std::this_thread::get_id();
        if (sync::detail::has_rw_owner_locked(*s, me)) {
            return fail(errc::misuse);
        }
        ++s->waiting_writers;
        auto waited = core::detail::wait_until(lk, s->cv_writers, d, tok, [&] {
            return !s->writer_active && s->active_readers.empty();
        });
        --s->waiting_writers;
        if (!waited) {
            const bool wake_writer =
                !s->writer_active && s->active_readers.empty() && s->waiting_writers > 0;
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
        if (s->writer_active || !s->active_readers.empty()) {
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
        MTHREAD_REQUIRE(!sync::detail::has_rw_owner_locked(*s, me));
        s->cv_readers.wait(lk, [&] { return !s->writer_active && s->waiting_writers == 0; });
        s->active_readers.push_back(me);
    }
    return read_guard{std::move(s), me};
}

result<read_guard> rw_lock::hold_shared_in(deadline d, const stop_token& tok) {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    std::thread::id me{};
    auto hook = core::detail::make_wakeup_hook(tok, s->mtx, s->cv_readers);
    {
        std::unique_lock lk(s->mtx);
        me = std::this_thread::get_id();
        if (sync::detail::has_rw_owner_locked(*s, me)) {
            return fail(errc::misuse);
        }
        auto waited = core::detail::wait_until(lk, s->cv_readers, d, tok, [&] {
            return !s->writer_active && s->waiting_writers == 0;
        });
        if (!waited) {
            return fail(waited.error());
        }
        s->active_readers.push_back(me);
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
        if (s->writer_active || s->waiting_writers > 0 ||
            sync::detail::has_rw_owner_locked(*s, me)) {
            return std::nullopt;
        }
        s->active_readers.push_back(me);
    }
    return read_guard{std::move(s), me};
}

latch::latch(std::ptrdiff_t expected) {
    MTHREAD_REQUIRE(expected >= 0);
    state_ = std::make_shared<sync::detail::latch_state>(expected);
}

result<latch> latch::create(std::ptrdiff_t expected) {
    if (expected < 0) {
        return fail(errc::invalid_argument);
    }
    return ok(latch{std::make_shared<sync::detail::latch_state>(expected)});
}

void latch::count_down(std::ptrdiff_t n) noexcept {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    bool notify = false;
    {
        std::scoped_lock lk(s->mtx);
        MTHREAD_REQUIRE(n >= 0 && n <= s->counter);
        s->counter -= n;
        notify = (n > 0 && s->counter == 0);
    }
    if (notify) {
        s->cv.notify_all();
    }
}

result<void> latch::await_in(deadline d, const stop_token& tok) {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    auto hook = core::detail::make_wakeup_hook(tok, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        return core::detail::wait_until(lk, s->cv, d, tok, [&] { return s->counter == 0; });
    }
}

barrier::barrier(std::ptrdiff_t expected) {
    MTHREAD_REQUIRE(expected > 0);
    state_ = std::make_shared<sync::detail::barrier_state>(expected);
}

result<barrier> barrier::create(std::ptrdiff_t expected) {
    if (expected <= 0) {
        return fail(errc::invalid_argument);
    }
    return ok(barrier{std::make_shared<sync::detail::barrier_state>(expected)});
}

result<void> barrier::arrive_and_await_in(deadline d, const stop_token& tok) {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    auto hook = core::detail::make_wakeup_hook(tok, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        const auto my_gen = s->generation;
        --s->remaining;
        if (s->remaining == 0) {
            s->remaining = s->expected;
            ++s->generation;
            lk.unlock();
            s->cv.notify_all();
            return ok();
        }
        auto waited =
            core::detail::wait_until(lk, s->cv, d, tok, [&] { return s->generation != my_gen; });
        if (!waited) {
            MTHREAD_REQUIRE(s->generation == my_gen);
            ++s->remaining;
            return fail(waited.error());
        }
    }
    return ok();
}

sharded_counter::sharded_counter()
    : state_(std::make_shared<sync::detail::sharded_counter_state>()) {}

void sharded_counter::add(std::int64_t delta) noexcept {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    s->shards[sync::detail::current_shard_index()].value.fetch_add(delta,
                                                                   std::memory_order_relaxed);
}

std::int64_t sharded_counter::load() const noexcept {
    auto s = state_;
    MTHREAD_REQUIRE(s != nullptr);
    std::uint64_t total = 0;
    for (const auto& shard : s->shards) {
        total += static_cast<std::uint64_t>(shard.value.load(std::memory_order_relaxed));
    }
    return static_cast<std::int64_t>(total);
}

} // namespace mthread
