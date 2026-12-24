module;
#include <mthread/macros.hpp>

export module mthread.sync:lock;

import std;
import mthread.core;

export namespace mthread::sync::detail {

struct lock_state;

MTHREAD_SYNC_API void release_lock_state(const std::shared_ptr<lock_state>& state) noexcept;

} // namespace mthread::sync::detail

export namespace mthread {

class lock;

class [[nodiscard]] lock_guard {
public:
    inline lock_guard() noexcept = default;
    inline ~lock_guard() noexcept { release(); }

    lock_guard(const lock_guard&) = delete;
    lock_guard& operator=(const lock_guard&) = delete;

    inline lock_guard(lock_guard&& other) noexcept : state_(std::move(other.state_)) {}

    inline lock_guard& operator=(lock_guard&& other) noexcept {
        if (this != &other) {
            release();
            state_ = std::move(other.state_);
        }
        return *this;
    }

    inline void release() noexcept {
        if (state_) {
            const auto state = std::move(state_);
            sync::detail::release_lock_state(state);
        }
    }

    [[nodiscard]] inline bool active() const noexcept { return state_ != nullptr; }

private:
    friend class lock;

    explicit inline lock_guard(std::shared_ptr<sync::detail::lock_state> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<sync::detail::lock_state> state_;
};

class lock {
public:
    MTHREAD_SYNC_API lock();
    inline ~lock() noexcept = default;

    lock(const lock&) = delete;
    lock& operator=(const lock&) = delete;

    inline lock(lock&&) noexcept = default;
    inline lock& operator=(lock&&) noexcept = default;

    [[nodiscard]] MTHREAD_SYNC_API lock_guard hold();
    [[nodiscard]] inline result<lock_guard> hold(const stop_token& st) {
        return hold_in(deadline::never(), st);
    }
    [[nodiscard]] MTHREAD_SYNC_API result<lock_guard> hold_in(deadline d,
                                                              const stop_token& st = {});
    [[nodiscard]] MTHREAD_SYNC_API std::optional<lock_guard> try_hold();

private:
    std::shared_ptr<sync::detail::lock_state> state_;
};

} // namespace mthread
