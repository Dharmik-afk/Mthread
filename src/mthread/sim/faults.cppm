module;
#include <mthread/macros.hpp>

export module mthread.sim:faults;

import std;
import mthread.core;

export namespace mthread {

inline constexpr std::uint32_t max_fault_rate_ppm = 1'000'000U;

// Deterministic fault-injection policy attached directly to a sim_scheduler.
// Uses integer parts-per-million so replays stay bit-identical across CPU architectures.
struct fault_policy {
    duration min_delay{duration::zero()};
    duration max_delay{duration::zero()};
    std::uint32_t drop_rate_ppm{0};
    std::uint32_t error_rate_ppm{0};
    errc injected_error{errc::resource_exhausted};
    std::size_t reorder_window{0}; // 0 = uniform over entire bucket, 1 = FIFO
};

[[nodiscard]] constexpr inline result<void> validate_fault_policy(const fault_policy& p) noexcept {
    if (p.min_delay < duration::zero() || p.max_delay < duration::zero() ||
        p.max_delay < p.min_delay || p.drop_rate_ppm > max_fault_rate_ppm ||
        p.error_rate_ppm > max_fault_rate_ppm || p.injected_error == errc::ok) {
        return fail(errc::invalid_argument);
    }
    return ok();
}

} // namespace mthread
