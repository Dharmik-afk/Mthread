module;
#include <mthread/macros.hpp>

export module mthread.sim:clock;

import std;
import mthread.core;
import mthread.time;

export namespace mthread {

// Deterministic virtual clock anchored at time_point{} (epoch zero).
// Never reads steady_clock, system_clock, or any OS time source.
class sim_clock {
public:
    constexpr inline sim_clock() noexcept = default;
    explicit constexpr inline sim_clock(time_point start) noexcept : now_(start) {}

    [[nodiscard]] constexpr inline time_point now() const noexcept { return now_; }

    inline void advance(duration delta) noexcept {
        if (delta <= duration::zero()) {
            return;
        }
        now_ = time::saturating_deadline(now_, delta);
    }

    inline void advance_to(time_point target) noexcept {
        if (target > now_) {
            now_ = target;
        }
    }

private:
    time_point now_{};
};

} // namespace mthread
