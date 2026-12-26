// Shared weak-memory litmus test for Chase-Lev work-stealing deque.
// Compiles under both GenMC (genmc -DMTHREAD_MODEL_CHECK=1 -std=c++20 litmus_chase_lev.cpp)
// and standard C++ / ASan / CTest using the exact production header.

#if !defined(MTHREAD_MODEL_CHECK)
#define MTHREAD_MODEL_CHECK 1
#endif
#define MTHREAD_CHASE_LEV_STATIC_CAPACITY 8

#include "../../src/mthread/exec/internal/chase_lev.hpp"

#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <thread>

namespace {

bool run_once() noexcept {
    constexpr int num_items = 4;
    mthread::exec::internal::chase_lev_deque<int> dq;
    std::atomic<int> seen[num_items + 1]{};
    std::atomic<int> total_taken{0};

    auto record = [&](int item) noexcept {
        if (item < 1 || item > num_items) {
            std::abort();
        }
        const int prev =
            seen[static_cast<std::size_t>(item)].fetch_add(1, std::memory_order_relaxed);
        if (prev != 0) {
            std::abort(); // double execution
        }
        total_taken.fetch_add(1, std::memory_order_relaxed);
    };

    std::atomic<bool> owner_done{false};

    std::thread thief1([&] {
        for (int i = 0; i < num_items * 2; ++i) {
            int val = 0;
            const auto res = dq.steal(val);
            if (res == mthread::exec::internal::steal_result::value) {
                record(val);
            } else if (res == mthread::exec::internal::steal_result::empty &&
                       owner_done.load(std::memory_order_acquire)) {
                break;
            }
        }
    });

    std::thread thief2([&] {
        for (int i = 0; i < num_items * 2; ++i) {
            int val = 0;
            const auto res = dq.steal(val);
            if (res == mthread::exec::internal::steal_result::value) {
                record(val);
            } else if (res == mthread::exec::internal::steal_result::empty &&
                       owner_done.load(std::memory_order_acquire)) {
                break;
            }
        }
    });

    for (int id = 1; id <= num_items; ++id) {
        if (!dq.push(id)) {
            std::abort();
        }
        if ((id % 2) == 0) {
            int val = 0;
            if (dq.pop(val)) {
                record(val);
            }
        }
    }

    int val = 0;
    while (dq.pop(val)) {
        record(val);
    }
    owner_done.store(true, std::memory_order_release);

    thief1.join();
    thief2.join();

    // Drain any element left if a thief aborted before owner finished.
    while (dq.pop(val)) {
        record(val);
    }

    if (total_taken.load(std::memory_order_relaxed) != num_items) {
        return false; // lost task
    }
    for (int id = 1; id <= num_items; ++id) {
        if (seen[static_cast<std::size_t>(id)].load(std::memory_order_relaxed) != 1) {
            return false;
        }
    }
    return true;
}

} // namespace

int main() {
#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    constexpr int iterations = 1;
#else
    constexpr int iterations = 250;
#endif
    for (int i = 0; i < iterations; ++i) {
        if (!run_once()) {
            return 1;
        }
    }
    return 0;
}
