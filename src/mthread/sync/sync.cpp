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

result<lock_guard> lock::hold(const wait_options& opts) const {
    auto s = state_;
    if (!s) {
        return fail(errc::misuse);
    }
    auto hook = core::detail::make_wakeup_hook(opts.stop, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        const auto me = std::this_thread::get_id();
        if (s->held && s->owner == me) {
            return fail(errc::misuse);
        }
        auto waited = core::detail::wait_with_options(lk, s->cv, opts, [&] { return !s->held; });
        if (!waited) {
            return fail(waited.error());
        }
        s->held = true;
        s->owner = me;
    }
    return ok(lock_guard{std::move(s)});
}

result<limit_guard> limit::hold(const wait_options& opts) const {
    auto s = state_;
    if (!s) {
        return fail(errc::misuse);
    }
    auto hook = core::detail::make_wakeup_hook(opts.stop, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        auto waited =
            core::detail::wait_with_options(lk, s->cv, opts, [&] { return s->free_slots > 0; });
        if (!waited) {
            return fail(waited.error());
        }
        --s->free_slots;
    }
    return ok(limit_guard{std::move(s)});
}

result<limit> make_limit(std::size_t n) {
    if (n < 1) {
        return fail(errc::invalid_argument);
    }
    return ok(limit{std::make_shared<sync::detail::limit_state>(n)});
}

event::event() : state_(std::make_shared<sync::detail::event_state>()) {}

void event::set() const noexcept {
    auto s = state_;
    if (!s) {
        return;
    }
    {
        std::scoped_lock lk(s->mtx);
        s->is_set = true;
        ++s->generation;
    }
    s->cv.notify_all();
}

void event::reset() const noexcept {
    auto s = state_;
    if (!s) {
        return;
    }
    std::scoped_lock lk(s->mtx);
    s->is_set = false;
}

result<bool> event::wait(const wait_options& opts) const {
    auto s = state_;
    if (!s) {
        return fail(errc::misuse);
    }
    auto hook = core::detail::make_wakeup_hook(opts.stop, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        const auto start = s->generation;
        auto waited = core::detail::wait_with_options(
            lk, s->cv, opts, [&] { return s->is_set || s->generation != start; });
        if (!waited) {
            if (waited.error() == errc::timed_out) {
                return ok(false);
            }
            return fail(waited.error());
        }
        return ok(true);
    }
}

} // namespace mthread
