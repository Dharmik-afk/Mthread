module;
#include <mthread/macros.hpp>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(__ANDROID__)
#include <sched.h>
#include <unistd.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#if defined(MTHREAD_HAS_LIBNUMA) && MTHREAD_HAS_LIBNUMA
#include <numa.h>
#endif
#endif

module mthread.os;

import std;

namespace mthread::os {

namespace {

#if defined(_WIN32) || defined(__ANDROID__) || defined(__linux__)
[[nodiscard]] std::size_t compute_affinity_cpu_index(std::size_t worker_index,
                                                     std::size_t core_offset,
                                                     std::size_t core_count,
                                                     std::size_t allowed_count) noexcept {
    const std::size_t effective_count =
        (core_count == 0) ? allowed_count : std::min(core_count, allowed_count);
    const std::size_t effective_offset = core_offset % allowed_count;
    return (effective_offset + (worker_index % effective_count)) % allowed_count;
}
#endif

} // namespace

bool set_current_thread_affinity(std::size_t worker_index, std::size_t core_offset,
                                 std::size_t core_count) noexcept {
#if defined(_WIN32)
    const WORD group_count = GetActiveProcessorGroupCount();
    if (group_count == 0) {
        return false;
    }
    DWORD total_cpus = 0;
    for (WORD g = 0; g < group_count; ++g) {
        total_cpus += GetActiveProcessorCount(g);
    }
    if (total_cpus == 0) {
        return false;
    }
    DWORD target = static_cast<DWORD>(
        compute_affinity_cpu_index(worker_index, core_offset, core_count, total_cpus));
    for (WORD g = 0; g < group_count; ++g) {
        const DWORD count = GetActiveProcessorCount(g);
        if (target < count) {
            GROUP_AFFINITY aff{};
            aff.Group = g;
            aff.Mask = static_cast<KAFFINITY>(1) << target;
            return SetThreadGroupAffinity(GetCurrentThread(), &aff, nullptr) != 0;
        }
        target -= count;
    }
    return false;
#elif defined(__ANDROID__)
    // Bionic lacks pthread_setaffinity_np; use sched_setaffinity(gettid(), ...).
    // Treat EPERM/EINVAL from cgroups, SELinux, or big.LITTLE hotplug as best-effort degradation.
    cpu_set_t allowed{};
    CPU_ZERO(&allowed);
    const pid_t tid = gettid();
    if (sched_getaffinity(tid, sizeof(allowed), &allowed) != 0) {
        return false;
    }
    const int allowed_count = CPU_COUNT(&allowed);
    if (allowed_count <= 0) {
        return false;
    }
    const std::size_t pick = compute_affinity_cpu_index(worker_index, core_offset, core_count,
                                                        static_cast<std::size_t>(allowed_count));
    std::size_t seen = 0;
    int chosen_cpu = -1;
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
        if (CPU_ISSET(cpu, &allowed)) {
            if (seen == pick) {
                chosen_cpu = cpu;
                break;
            }
            ++seen;
        }
    }
    if (chosen_cpu < 0) {
        return false;
    }
    cpu_set_t target{};
    CPU_ZERO(&target);
    CPU_SET(chosen_cpu, &target);
    return sched_setaffinity(tid, sizeof(target), &target) == 0;
#elif defined(__linux__)
    cpu_set_t allowed{};
    CPU_ZERO(&allowed);
    if (pthread_getaffinity_np(pthread_self(), sizeof(allowed), &allowed) != 0) {
        return false;
    }
    const int allowed_count = CPU_COUNT(&allowed);
    if (allowed_count <= 0) {
        return false;
    }
    const std::size_t pick = compute_affinity_cpu_index(worker_index, core_offset, core_count,
                                                        static_cast<std::size_t>(allowed_count));
    std::size_t seen = 0;
    int chosen_cpu = -1;
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-conversion"
#endif
        const bool is_set = CPU_ISSET(cpu, &allowed) != 0;
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
        if (is_set) {
            if (seen == pick) {
                chosen_cpu = cpu;
                break;
            }
            ++seen;
        }
    }
    if (chosen_cpu < 0) {
        return false;
    }
    cpu_set_t target{};
    CPU_ZERO(&target);
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-conversion"
#endif
    CPU_SET(chosen_cpu, &target);
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
    return pthread_setaffinity_np(pthread_self(), sizeof(target), &target) == 0;
#else
    (void)worker_index;
    (void)core_offset;
    (void)core_count;
    return false;
#endif
}

} // namespace mthread::os
