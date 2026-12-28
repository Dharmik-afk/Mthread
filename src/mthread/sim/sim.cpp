module;
#include <mthread/macros.hpp>

module mthread.sim;

import std;

namespace mthread::sim_detail {

namespace {

std::atomic<std::uint64_t> g_next_sim_manager_owner_id{1};

} // namespace

std::uint64_t next_sim_manager_owner_id() noexcept {
    return g_next_sim_manager_owner_id.fetch_add(1, std::memory_order_relaxed);
}

} // namespace mthread::sim_detail

namespace mthread::abi {

int sim_abi_version() noexcept {
    return (MTHREAD_VERSION_MAJOR * 10000) + (MTHREAD_VERSION_MINOR * 100) + MTHREAD_VERSION_PATCH;
}

} // namespace mthread::abi
