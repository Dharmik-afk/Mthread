module;
#include <mthread/macros.hpp>

export module mthread.sync:limit;

import std;
import mthread.core;

export namespace mthread::sync::detail {

struct limit_state;

MTHREAD_SYNC_API void release_limit_state(const std::shared_ptr<limit_state>& state) noexcept;

} // namespace mthread::sync::detail

export namespace mthread {

class limit;

class [[nodiscard]] limit_guard {
public:
    inline limit_guard() noexcept = default;
    inline ~limit_guard() noexcept { release(); }

    limit_guard(const limit_guard&) = delete;
    limit_guard& operator=(const limit_guard&) = delete;

    inline limit_guard(limit_guard&& other) noexcept : state_(std::move(other.state_)) {}

    inline limit_guard& operator=(limit_guard&& other) noexcept {
        if (this != &other) {
            release();
            state_ = std::move(other.state_);
        }
        return *this;
    }

    inline void release() noexcept {
        if (state_) {
            const auto state = std::move(state_);
            sync::detail::release_limit_state(state);
        }
    }

    [[nodiscard]] inline bool active() const noexcept { return state_ != nullptr; }

private:
    friend class limit;

    explicit inline limit_guard(std::shared_ptr<sync::detail::limit_state> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<sync::detail::limit_state> state_;
};

class limit {
public:
    inline limit() noexcept = default;

    [[nodiscard]] MTHREAD_SYNC_API result<limit_guard> hold(const wait_options& opts = {}) const;

private:
    friend MTHREAD_SYNC_API result<limit> make_limit(std::size_t n);

    explicit inline limit(std::shared_ptr<sync::detail::limit_state> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<sync::detail::limit_state> state_;
};

[[nodiscard]] MTHREAD_SYNC_API result<limit> make_limit(std::size_t n);

} // namespace mthread
