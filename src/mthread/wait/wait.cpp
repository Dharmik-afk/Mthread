module;
#include <mthread/macros.hpp>

module mthread.wait;

import std;
import mthread.core;

namespace mthread::wait {

stop_hook make_wakeup_hook(const stop_token& stop, std::mutex& mtx, std::condition_variable& cv) {
    if (!stop.valid()) {
        return {};
    }
    return stop.on_request([&mtx, &cv]() noexcept {
        {
            std::scoped_lock lk(mtx);
        }
        cv.notify_all();
    });
}

} // namespace mthread::wait
