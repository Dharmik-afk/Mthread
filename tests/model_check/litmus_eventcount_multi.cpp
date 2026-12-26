// Shared weak-memory litmus test for two-phase lock-free eventcount with 2 concurrent consumers.
// Compiles under both GenMC (genmc -DMTHREAD_MODEL_CHECK=1 -DMTHREAD_GENMC_SINGLE_SHOT=1 -std=c++20
// litmus_eventcount_multi.cpp) and standard C++ / ASan / CTest using the exact production header.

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
    std::atomic<int> woken_count{0};

    auto consumer_fn = [&]() noexcept {
        const std::uint64_t epoch = ec.prepare_wait();
        if (work_ready.load(std::memory_order_acquire) != 0) {
            ec.cancel_wait();
            woken_count.fetch_add(1, std::memory_order_release);
            return;
        }
        while (!ec.epoch_changed(epoch)) {
            if (work_ready.load(std::memory_order_acquire) != 0 && !ec.epoch_changed(epoch)) {
                std::this_thread::yield();
            }
        }
        ec.finish_wait();
        woken_count.fetch_add(1, std::memory_order_release);
    };

    std::thread c1(consumer_fn);
    std::thread c2(consumer_fn);

    std::thread producer([&]() noexcept {
        work_ready.store(1, std::memory_order_release);
        ec.notify_signal();
    });

    producer.join();
    c1.join();
    c2.join();
    return woken_count.load(std::memory_order_acquire) == 2;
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
