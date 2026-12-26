// Shared weak-memory litmus test for two-phase lock-free eventcount.
// Compiles under both GenMC (genmc -DMTHREAD_MODEL_CHECK=1 -DMTHREAD_GENMC_SINGLE_SHOT=1 -std=c++20
// litmus_eventcount.cpp) and standard C++ / ASan / CTest using the exact production header.

#if !defined(MTHREAD_MODEL_CHECK)
#define MTHREAD_MODEL_CHECK 1
#endif

#include "../../src/mthread/exec/internal/eventcount.hpp"

#include <atomic>
#include <cstdint>
#include <thread>

namespace {

bool run_once() noexcept {
    mthread::exec::internal::eventcount ec;
    std::atomic<int> work_ready{0};
    std::atomic<bool> observed_wakeup{false};

    std::thread consumer([&] {
        const std::uint64_t epoch = ec.prepare_wait();
        if (work_ready.load(std::memory_order_acquire) != 0) {
            ec.cancel_wait();
            observed_wakeup.store(true, std::memory_order_release);
            return;
        }
        // Wait until either work_ready becomes visible or notify advances epoch.
        while (!ec.epoch_changed(epoch)) {
            if (work_ready.load(std::memory_order_acquire) != 0 && !ec.epoch_changed(epoch)) {
                // Producer has set work_ready and is about to execute notify_signal().
                std::this_thread::yield();
            }
        }
        ec.finish_wait();
        observed_wakeup.store(true, std::memory_order_release);
    });

    std::thread producer([&] {
        work_ready.store(1, std::memory_order_release);
        ec.notify_signal();
    });

    producer.join();
    consumer.join();
    return observed_wakeup.load(std::memory_order_acquire);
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
