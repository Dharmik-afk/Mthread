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

    MTHREAD_SYNC_API void set() const noexcept;
    MTHREAD_SYNC_API void reset() const noexcept;

    // Returns true once set, false on timeout, or cancelled on stop.
    [[nodiscard]] MTHREAD_SYNC_API result<bool> wait(const wait_options& opts = {}) const;

private:
    std::shared_ptr<sync::detail::event_state> state_;
};

[[nodiscard]] inline event make_event() {
    return event{};
}

} // namespace mthread
