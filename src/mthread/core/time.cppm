module;
#include <mthread/macros.hpp>

export module mthread.core:time;

import std;

export namespace mthread {

using clock = std::chrono::steady_clock;
using duration = std::chrono::nanoseconds;
using time_point = clock::time_point;

} // namespace mthread

export namespace mthread::core::detail {

[[nodiscard]] constexpr inline time_point saturating_deadline(time_point now,
                                                              duration dur) noexcept {
    if (dur <= duration::zero()) {
        return now;
    }
    if (now.time_since_epoch() >= duration::zero() && dur >= (time_point::max() - now)) {
        return time_point::max();
    }
    return now + dur;
}

} // namespace mthread::core::detail
