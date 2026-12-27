module;
#include <mthread/macros.hpp>

export module mthread.time;

import std;

export namespace mthread::time {

using clock = std::chrono::steady_clock;
using duration = std::chrono::nanoseconds;
using time_point = clock::time_point;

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

template <typename Rep, typename Period>
[[nodiscard]] constexpr inline duration
saturating_duration(std::chrono::duration<Rep, Period> d) noexcept {
    using src_dur = std::chrono::duration<Rep, Period>;
    if (d <= src_dur::zero()) {
        return duration::zero();
    }
    if constexpr (std::is_floating_point_v<Rep>) {
        using ld_ns = std::chrono::duration<long double, std::nano>;
        // 2^63 - 1024 is strictly < INT64_MAX and exact in IEEE-754 double & long double.
        constexpr long double max_safe_ns = 9223372036854774784.0L;
        const long double ns = std::chrono::duration_cast<ld_ns>(d).count();
        if (!(ns < max_safe_ns)) {
            return duration::max();
        }
        return duration{static_cast<duration::rep>(ns)};
    } else {
        using umax = std::uintmax_t;
        constexpr umax max_ns_u = static_cast<umax>(duration::max().count());
        using ratio = std::ratio_divide<Period, std::nano>;
        constexpr umax num = static_cast<umax>(ratio::num);
        constexpr umax den = static_cast<umax>(ratio::den);
        const umax raw = static_cast<umax>(d.count());
        const umax whole = raw / den;
        if (whole > max_ns_u / num) {
            return duration::max();
        }
        const umax whole_ns = whole * num;
        const umax rem = raw % den;
        const umax budget = max_ns_u - whole_ns;
        if (rem > (budget * den) / num && rem > ((max_ns_u / num) * den)) {
            return duration::max();
        }
        if (rem > 0 && num > (max_ns_u / rem)) {
            if ((rem / den) > (budget / num)) {
                return duration::max();
            }
        }
        const umax rem_ns =
            (rem <= (std::numeric_limits<umax>::max() / num)) ? ((rem * num) / den) : max_ns_u;
        if (rem_ns >= budget) {
            return duration::max();
        }
        return duration{static_cast<duration::rep>(whole_ns + rem_ns)};
    }
}

} // namespace mthread::time

export namespace mthread::abi {

[[nodiscard]] MTHREAD_TIME_API int time_abi_version() noexcept;

} // namespace mthread::abi

module :private;

namespace mthread::abi {

int time_abi_version() noexcept {
    return (MTHREAD_VERSION_MAJOR * 10000) + (MTHREAD_VERSION_MINOR * 100) + MTHREAD_VERSION_PATCH;
}

} // namespace mthread::abi
