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
    explicit MTHREAD_SYNC_API limit(std::size_t slots);
    inline ~limit() noexcept = default;

    limit(const limit&) = delete;
    limit& operator=(const limit&) = delete;

    inline limit(limit&&) noexcept = default;
    inline limit& operator=(limit&&) noexcept = default;

    [[nodiscard]] static MTHREAD_SYNC_API result<limit> create(std::size_t slots);

    [[nodiscard]] MTHREAD_SYNC_API limit_guard hold();
    [[nodiscard]] inline result<limit_guard> hold(const stop_token& st) {
        return hold_in(deadline::never(), st);
    }
    [[nodiscard]] MTHREAD_SYNC_API result<limit_guard> hold_in(deadline d,
                                                               const stop_token& st = {});
    [[nodiscard]] MTHREAD_SYNC_API std::optional<limit_guard> try_hold();

private:
    explicit inline limit(std::shared_ptr<sync::detail::limit_state> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<sync::detail::limit_state> state_;
};

} // namespace mthread
