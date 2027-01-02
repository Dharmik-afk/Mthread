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
        static_assert(sizeof(Rep) <= sizeof(std::uintmax_t),
                      "saturating_duration requires Rep no wider than uintmax_t");
        static_assert(Period::num > 0 && Period::den > 0, "duration ratio must be positive");
        using umax = std::uintmax_t;
        constexpr umax max_ns_u = static_cast<umax>(duration::max().count());
        constexpr umax k_ns_per_sec = 1'000'000'000ULL;
        constexpr umax p_num = static_cast<umax>(Period::num);
        constexpr umax p_den = static_cast<umax>(Period::den);
        constexpr umax g1 = std::gcd(p_num, p_den);
        constexpr umax r_num = p_num / g1;
        constexpr umax r_den = p_den / g1;
        constexpr umax g2 = std::gcd(k_ns_per_sec, r_den);
        constexpr umax ns_factor = k_ns_per_sec / g2;
        constexpr umax den = r_den / g2;
        const umax raw = static_cast<umax>(d.count());
#if defined(__SIZEOF_INT128__)
        // Avoid std::ratio_divide<Period, std::nano> overflow and keep every intermediate < 2^128.
        __extension__ using u128 = unsigned __int128;
        const u128 raw128 = static_cast<u128>(raw);
        const u128 num128 = static_cast<u128>(r_num) * static_cast<u128>(ns_factor); // < 2^93
        const u128 den128 = static_cast<u128>(den);                                  // < 2^63
        const u128 max128 = static_cast<u128>(max_ns_u);
        const u128 whole = raw128 / den128;
        if (whole > max128 / num128) {
            return duration::max();
        }
        const u128 whole_ns = whole * num128;
        const u128 budget = max128 - whole_ns;
        const u128 rem = raw128 % den128;                  // < 2^63
        const u128 step1 = rem * static_cast<u128>(r_num); // < 2^126
        const u128 q1 = step1 / den128;
        const u128 f128 = static_cast<u128>(ns_factor); // < 2^30
        if (q1 > budget / f128) {
            return duration::max();
        }
        const u128 q1_ns = q1 * f128;
        const u128 rem1 = step1 % den128;           // < 2^63
        const u128 rem_ns = (rem1 * f128) / den128; // rem1 * f128 < 2^93
        if (rem_ns >= budget - q1_ns) {
            return duration::max();
        }
        return duration{static_cast<duration::rep>(whole_ns + q1_ns + rem_ns)};
#else
        // Overflow-free exact floor(raw * r_num * ns_factor / den) without 128-bit integers.
        // Step 1: exact (q0, r0) = divmod(raw * r_num, den), capped by max_ns_u / ns_factor.
        constexpr umax q0_limit = max_ns_u / ns_factor;
        umax q0 = 0;
        umax r0 = 0;
        umax a_q = raw / den;
        umax a_r = raw % den;
        umax b = r_num;
        while (b > 0) {
            if ((b & 1U) != 0U) {
                if (a_q > q0_limit - q0) {
                    return duration::max();
                }
                q0 += a_q;
                if (a_r >= den - r0) {
                    r0 -= (den - a_r);
                    ++q0;
                    if (q0 > q0_limit) {
                        return duration::max();
                    }
                } else {
                    r0 += a_r;
                }
            }
            b >>= 1U;
            if (b > 0) {
                if (a_q > q0_limit || a_q > q0_limit - a_q) {
                    return duration::max();
                }
                a_q *= 2;
                if (a_r >= den - a_r) {
                    a_r -= (den - a_r);
                    ++a_q;
                    if (a_q > q0_limit) {
                        return duration::max();
                    }
                } else {
                    a_r *= 2;
                }
            }
        }
        // Step 2: add exact floor(r0 * ns_factor / den) against remaining budget.
        const umax base_ns = q0 * ns_factor;
        const umax budget = max_ns_u - base_ns;
        umax acc_q = 0;
        umax acc_r = 0;
        a_q = 0; // r0 < den
        a_r = r0;
        b = ns_factor;
        while (b > 0) {
            if ((b & 1U) != 0U) {
                if (a_q >= budget - acc_q) {
                    return duration::max();
                }
                acc_q += a_q;
                if (a_r >= den - acc_r) {
                    acc_r -= (den - a_r);
                    ++acc_q;
                    if (acc_q >= budget) {
                        return duration::max();
                    }
                } else {
                    acc_r += a_r;
                }
            }
            b >>= 1U;
            if (b > 0) {
                if (a_q >= budget - a_q) {
                    return duration::max();
                }
                a_q *= 2;
                if (a_r >= den - a_r) {
                    a_r -= (den - a_r);
                    ++a_q;
                    if (a_q >= budget) {
                        return duration::max();
                    }
                } else {
                    a_r *= 2;
                }
            }
        }
        return duration{static_cast<duration::rep>(base_ns + acc_q)};
#endif
    }
}

} // namespace mthread::time

export namespace mthread::abi {

[[nodiscard]] MTHREAD_TIME_API int time_abi_version() noexcept;

} // namespace mthread::abi
