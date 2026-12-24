module;
#include <mthread/macros.hpp>

export module mthread.sync:event;

import std;
import mthread.core;

export namespace mthread::sync::detail {

struct event_state;

} // namespace mthread::sync::detail

export namespace mthread {

class event {
public:
    MTHREAD_SYNC_API event();
    inline ~event() noexcept = default;

    event(const event&) = delete;
    event& operator=(const event&) = delete;

    inline event(event&&) noexcept = default;
    inline event& operator=(event&&) noexcept = default;

    MTHREAD_SYNC_API void set() noexcept;
    MTHREAD_SYNC_API void reset() noexcept;
    [[nodiscard]] MTHREAD_SYNC_API bool is_set() const noexcept;

    [[nodiscard]] inline result<void> await(const stop_token& st = {}) {
        return await_in(deadline::never(), st);
    }
    [[nodiscard]] MTHREAD_SYNC_API result<void> await_in(deadline d, const stop_token& st = {});

private:
    std::shared_ptr<sync::detail::event_state> state_;
};

} // namespace mthread
