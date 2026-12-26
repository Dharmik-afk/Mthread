module;
#include <mthread/macros.hpp>

export module mthread.wait;

import std;
import mthread.core;

export namespace mthread::wait {

// Registers a stop hook BEFORE locking `mtx` so lock ordering is always:
// hook construction -> mtx lock -> cv wait -> mtx unlock -> hook destruction.
[[nodiscard]] MTHREAD_WAIT_API stop_hook make_wakeup_hook(const stop_token& stop, std::mutex& mtx,
                                                          std::condition_variable& cv);

template <typename Pred>
[[nodiscard]] inline result<void> wait_until(std::unique_lock<std::mutex>& lk,
                                             std::condition_variable& cv, deadline d,
                                             const stop_token& stop, Pred&& pred) {
    if (pred()) {
        return ok();
    }
    if (stop.requested()) {
        return fail(errc::cancelled);
    }
    const auto when = d.when();
    if (when != time_point::max()) {
        while (!pred() && !stop.requested()) {
            const auto now = clock::now();
            if (now >= when) {
                break;
            }
            const auto slice = std::min(when - now, duration{std::chrono::hours{24}});
            (void)cv.wait_until(lk, now + slice, [&] { return pred() || stop.requested(); });
        }
    } else {
        cv.wait(lk, [&] { return pred() || stop.requested(); });
    }
    if (pred()) {
        return ok();
    }
    if (stop.requested()) {
        return fail(errc::cancelled);
    }
    return fail(errc::timed_out);
}

} // namespace mthread::wait
