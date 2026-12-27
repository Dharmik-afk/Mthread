module;
#include <mthread/macros.hpp>

export module mthread.core:time;

import std;
import mthread.time;

export namespace mthread {

using clock = std::chrono::steady_clock;
using duration = std::chrono::nanoseconds;
using time_point = clock::time_point;

} // namespace mthread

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
        const auto dur = time::saturating_duration(d);
        if (dur <= duration::zero()) {
            when_ = clock::now();
        } else if (dur == duration::max()) {
            when_ = time_point::max();
        } else {
            when_ = time::saturating_deadline(clock::now(), dur);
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

    template <typename Dur = duration>
        requires requires {
            typename Dur::rep;
            typename Dur::period;
        }
    [[nodiscard]] inline Dur remaining() const noexcept {
        if (when_ == time_point::max()) {
            return Dur::max();
        }
        const auto now = clock::now();
        if (now >= when_) {
            return Dur::zero();
        }
        return std::chrono::duration_cast<Dur>(when_ - now);
    }

    [[nodiscard]] constexpr inline time_point when() const noexcept { return when_; }

    friend constexpr bool operator==(deadline, deadline) noexcept = default;

private:
    time_point when_{time_point::max()};
};

} // namespace mthread
