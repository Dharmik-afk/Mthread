module;
#include <mthread/macros.hpp>

export module mthread.manager:topology;

import std;
import mthread.exec;

export namespace mthread {

enum class topology_policy : std::uint8_t {
    none,
    partition_cores,
};

} // namespace mthread

namespace mthread::manager_detail {

[[nodiscard]] inline bool has_explicit_affinity(const pool_options& opts) noexcept {
    return opts.affinity != affinity_policy::none || opts.affinity_offset != 0 ||
           opts.affinity_count != 0;
}

// Derives disjoint core ranges strictly through public pool_options fields
// (affinity_policy, affinity_offset, affinity_count) per the Manual-Equivalence Rule.
// Explicit user affinity options win independently per pool.
[[nodiscard]] inline std::pair<pool_options, pool_options>
resolve_pool_options(topology_policy policy, std::size_t compute_threads,
                     const pool_options& compute_opts, std::size_t blocking_threads,
                     const pool_options& blocking_opts, std::size_t hardware_cpus) noexcept {
    pool_options comp = compute_opts;
    pool_options block = blocking_opts;
    if (policy != topology_policy::partition_cores || blocking_threads == 0 || hardware_cpus < 2) {
        return {comp, block};
    }
    const std::size_t desired_compute =
        (compute_threads == 0) ? std::max<std::size_t>(1, hardware_cpus / 2) : compute_threads;
    const std::size_t compute_share =
        std::clamp<std::size_t>(desired_compute, 1, hardware_cpus - 1);

    if (!has_explicit_affinity(comp)) {
        comp.affinity = affinity_policy::round_robin;
        comp.affinity_offset = 0;
        comp.affinity_count = compute_share;
    }
    if (!has_explicit_affinity(block)) {
        block.affinity = affinity_policy::round_robin;
        block.affinity_offset = compute_share;
        block.affinity_count = hardware_cpus - compute_share;
    }
    return {comp, block};
}

} // namespace mthread::manager_detail
