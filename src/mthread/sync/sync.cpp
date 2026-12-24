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

} // namespace mthread
