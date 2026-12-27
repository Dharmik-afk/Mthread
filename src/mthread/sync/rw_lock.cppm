module;
#include <mthread/macros.hpp>

export module mthread.sync:rw_lock;

import std;
import mthread.core;

namespace mthread::sync {

struct rw_lock_state;

MTHREAD_SYNC_API void
release_write_lock_state(const std::shared_ptr<rw_lock_state>& state) noexcept;
MTHREAD_SYNC_API void release_read_lock_state(const std::shared_ptr<rw_lock_state>& state,
                                              std::thread::id owner) noexcept;

} // namespace mthread::sync

export namespace mthread {

class rw_lock;

class [[nodiscard]] write_guard {
public:
    inline write_guard() noexcept = default;
    inline ~write_guard() noexcept { release(); }

    write_guard(const write_guard&) = delete;
    write_guard& operator=(const write_guard&) = delete;

    inline write_guard(write_guard&& other) noexcept : state_(std::move(other.state_)) {}

    inline write_guard& operator=(write_guard&& other) noexcept {
        if (this != &other) {
            release();
            state_ = std::move(other.state_);
        }
        return *this;
    }

    inline void release() noexcept {
        if (state_) {
            const auto state = std::move(state_);
            sync::release_write_lock_state(state);
        }
    }

    [[nodiscard]] inline bool active() const noexcept { return state_ != nullptr; }

private:
    friend class rw_lock;

    explicit inline write_guard(std::shared_ptr<sync::rw_lock_state> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<sync::rw_lock_state> state_;
};

// Move-only shared ownership guard. Moving a read_guard to another thread keeps the acquiring
// thread recorded as owner until the moved guard releases.
class [[nodiscard]] read_guard {
public:
    inline read_guard() noexcept = default;
    inline ~read_guard() noexcept { release(); }

    read_guard(const read_guard&) = delete;
    read_guard& operator=(const read_guard&) = delete;

    inline read_guard(read_guard&& other) noexcept
        : state_(std::move(other.state_)), owner_(other.owner_) {
        other.owner_ = {};
    }

    inline read_guard& operator=(read_guard&& other) noexcept {
        if (this != &other) {
            release();
            state_ = std::move(other.state_);
            owner_ = other.owner_;
            other.owner_ = {};
        }
        return *this;
    }

    inline void release() noexcept {
        if (state_) {
            const auto state = std::move(state_);
            const auto owner = owner_;
            owner_ = {};
            sync::release_read_lock_state(state, owner);
        }
    }

    [[nodiscard]] inline bool active() const noexcept { return state_ != nullptr; }

private:
    friend class rw_lock;

    inline read_guard(std::shared_ptr<sync::rw_lock_state> state, std::thread::id owner) noexcept
        : state_(std::move(state)), owner_(owner) {}

    std::shared_ptr<sync::rw_lock_state> state_;
    std::thread::id owner_{};
};

class rw_lock {
public:
    MTHREAD_SYNC_API rw_lock();
    inline ~rw_lock() noexcept = default;

    rw_lock(const rw_lock&) = delete;
    rw_lock& operator=(const rw_lock&) = delete;

    inline rw_lock(rw_lock&&) noexcept = default;
    inline rw_lock& operator=(rw_lock&&) noexcept = default;

    [[nodiscard]] MTHREAD_SYNC_API write_guard hold();
    [[nodiscard]] inline result<write_guard> hold(const stop_token& tok) {
        return hold_in(deadline::never(), tok);
    }
    [[nodiscard]] MTHREAD_SYNC_API result<write_guard> hold_in(deadline d,
                                                               const stop_token& tok = {});
    [[nodiscard]] MTHREAD_SYNC_API std::optional<write_guard> try_hold();

    [[nodiscard]] MTHREAD_SYNC_API read_guard hold_shared();
    [[nodiscard]] inline result<read_guard> hold_shared(const stop_token& tok) {
        return hold_shared_in(deadline::never(), tok);
    }
    [[nodiscard]] MTHREAD_SYNC_API result<read_guard> hold_shared_in(deadline d,
                                                                     const stop_token& tok = {});
    // Returns `std::nullopt` if contended, a writer is waiting, or this thread already holds the
    // lock (fallible `hold_shared*` overloads report `errc::misuse` on self-re-entry).
    [[nodiscard]] MTHREAD_SYNC_API std::optional<read_guard> try_hold_shared();

private:
    std::shared_ptr<sync::rw_lock_state> state_;
};

} // namespace mthread
