module;
#include <mthread/macros.hpp>

export module mthread.sync:barrier;

import std;
import mthread.core;

export namespace mthread::sync::detail {

struct barrier_state;

} // namespace mthread::sync::detail

export namespace mthread {

// Reusable multi-phase barrier. Expects at most `expected` concurrent callers per phase.
// Calling arrive_and_drop() after `expected` reaches 0 terminates via MTHREAD_REQUIRE.
class barrier {
public:
    explicit MTHREAD_SYNC_API barrier(std::ptrdiff_t expected);
    inline ~barrier() noexcept = default;

    barrier(const barrier&) = delete;
    barrier& operator=(const barrier&) = delete;

    inline barrier(barrier&&) noexcept = default;
    inline barrier& operator=(barrier&&) noexcept = default;

    [[nodiscard]] static MTHREAD_SYNC_API result<barrier> create(std::ptrdiff_t expected);

    MTHREAD_SYNC_API void arrive_and_drop() noexcept;

    [[nodiscard]] inline result<void> arrive_and_await(const stop_token& tok = {}) {
        return arrive_and_await_in(deadline::never(), tok);
    }
    [[nodiscard]] MTHREAD_SYNC_API result<void> arrive_and_await_in(deadline d,
                                                                    const stop_token& tok = {});

private:
    explicit inline barrier(std::shared_ptr<sync::detail::barrier_state> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<sync::detail::barrier_state> state_;
};

} // namespace mthread
