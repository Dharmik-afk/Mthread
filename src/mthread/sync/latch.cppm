module;
#include <mthread/macros.hpp>

export module mthread.sync:latch;

import std;
import mthread.core;

export namespace mthread::sync::detail {

struct latch_state;

} // namespace mthread::sync::detail

export namespace mthread {

class latch {
public:
    explicit MTHREAD_SYNC_API latch(std::ptrdiff_t expected);
    inline ~latch() noexcept = default;

    latch(const latch&) = delete;
    latch& operator=(const latch&) = delete;

    inline latch(latch&&) noexcept = default;
    inline latch& operator=(latch&&) noexcept = default;

    [[nodiscard]] static MTHREAD_SYNC_API result<latch> create(std::ptrdiff_t expected);

    MTHREAD_SYNC_API void count_down(std::ptrdiff_t n = 1) noexcept;

    [[nodiscard]] MTHREAD_SYNC_API bool try_await() const noexcept;

    [[nodiscard]] inline result<void> await(const stop_token& tok = {}) {
        return await_in(deadline::never(), tok);
    }
    [[nodiscard]] MTHREAD_SYNC_API result<void> await_in(deadline d, const stop_token& tok = {});

    [[nodiscard]] inline result<void> arrive_and_await(std::ptrdiff_t n = 1,
                                                       const stop_token& tok = {}) {
        return arrive_and_await_in(deadline::never(), n, tok);
    }
    [[nodiscard]] MTHREAD_SYNC_API result<void>
    arrive_and_await_in(deadline d, std::ptrdiff_t n = 1, const stop_token& tok = {});

private:
    explicit inline latch(std::shared_ptr<sync::detail::latch_state> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<sync::detail::latch_state> state_;
};

} // namespace mthread
