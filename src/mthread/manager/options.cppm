module;
#include <mthread/macros.hpp>

export module mthread.manager:options;

import std;
import mthread.exec;
import :topology;

export namespace mthread {

struct manager_options {
    std::size_t compute_threads{0};                  // 0 = hardware concurrency
    pool_options compute{};                          // forwarded verbatim to compute worker_pool
    std::size_t blocking_threads{0};                 // 0 = no blocking pool
    pool_options blocking{};                         // forwarded verbatim to blocking worker_pool
    topology_policy topology{topology_policy::none}; // derives pool_options when enabled
};

[[nodiscard]] inline std::pair<pool_options, pool_options>
resolve_topology_options(const manager_options& opts,
                         std::size_t hardware_cpus = std::thread::hardware_concurrency()) noexcept {
    return manager_detail::resolve_pool_options(opts.topology, opts.compute_threads, opts.compute,
                                                opts.blocking_threads, opts.blocking,
                                                std::max<std::size_t>(1, hardware_cpus));
}

} // namespace mthread
