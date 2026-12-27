module;
#include <mthread/macros.hpp>

export module mthread.sync:event;

import std;
import mthread.core;

namespace mthread::sync {

struct event_state;

MTHREAD_SYNC_API void signal_event_state(event_state& state) noexcept;

} // namespace mthread::sync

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
    friend MTHREAD_SYNC_API stop_hook notify_on_stop(const stop_token& tok, event& ev);

    std::shared_ptr<sync::event_state> state_;
};

// Signals `ev` once when `tok` requests stop (or immediately if already stopped), using a weak
// reference so `ev` may be destroyed before `tok` fires without dangling.
[[nodiscard]] MTHREAD_SYNC_API stop_hook notify_on_stop(const stop_token& tok, event& ev);

} // namespace mthread
