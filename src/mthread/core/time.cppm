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
        // rem < den; check if rem * num overflows or exceeds remaining budget.
        const umax budget = max_ns_u - whole_ns;
        if (rem > (budget * den) / num && rem > ((max_ns_u / num) * den)) {
            return duration::max();
        }
        if (rem > 0 && num > (max_ns_u / rem)) {
            // Compute exact ceil-safe check via __uint128_t when available, else guard via budget.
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

} // namespace mthread::core::detail

export namespace mthread {

class stopwatch {
public:
    inline stopwatch() noexcept : start_(clock::now()) {}

    template <typename Dur = duration>
        requires requires {
            typename Dur::rep;
            typename Dur::period;
        }
    [[nodiscard]] inline Dur elapsed() const noexcept {
        return std::chrono::duration_cast<Dur>(clock::now() - start_);
    }

    inline void reset() noexcept { start_ = clock::now(); }

private:
    time_point start_;
};

class deadline {
public:
    constexpr inline deadline() noexcept = default;

    template <typename Rep, typename Period>
    explicit(false) inline deadline(std::chrono::duration<Rep, Period> d) noexcept {
        const auto dur = core::detail::saturating_duration(d);
        if (dur <= duration::zero()) {
            when_ = clock::now();
        } else if (dur == duration::max()) {
            when_ = time_point::max();
        } else {
            when_ = core::detail::saturating_deadline(clock::now(), dur);
        }
    }

    [[nodiscard]] static constexpr inline deadline at(time_point t) noexcept {
        deadline out;
        out.when_ = t;
        return out;
    }

    [[nodiscard]] static constexpr inline deadline never() noexcept { return deadline{}; }

    [[nodiscard]] inline bool expired() const noexcept {
        return when_ != time_point::max() && clock::now() >= when_;
    }

    [[nodiscard]] inline duration remaining() const noexcept {
        if (when_ == time_point::max()) {
            return duration::max();
        }
        const auto now = clock::now();
        if (now >= when_) {
            return duration::zero();
        }
        return when_ - now;
    }

    [[nodiscard]] constexpr inline time_point when() const noexcept { return when_; }

    friend constexpr bool operator==(deadline, deadline) noexcept = default;

private:
    time_point when_{time_point::max()};
};

} // namespace mthread
