// Shared weak-memory litmus test for two-phase lock-free eventcount.
// Compiles under both GenMC (via python3 scripts/RunModelCheck.py --tool genmc)
// and standard C++ / ASan / CTest using the exact production header.

#if !defined(MTHREAD_MODEL_CHECK)
#define MTHREAD_MODEL_CHECK 1
#endif

#include "eventcount.hpp"

#include <atomic>
#include <cstdint>
#include <cstdlib>

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
#include <pthread.h>
#include <sched.h>
#else
#include <thread>
#endif

namespace {

inline void mc_yield() noexcept {
#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    (void)sched_yield();
#else
    std::this_thread::yield();
#endif
}

struct eventcount_ctx {
    mthread::exec::eventcount ec{};
    std::atomic<int> work_ready{0};
    std::atomic<bool> observed_wakeup{false};

    void run_consumer() noexcept {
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
                mc_yield();
            }
        }
        ec.finish_wait();
        observed_wakeup.store(true, std::memory_order_release);
    }

    void run_producer() noexcept {
        work_ready.store(1, std::memory_order_release);
        ec.notify_signal();
    }
};

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
extern "C" void* mthread_mc_eventcount_consumer(void* arg) {
    static_cast<eventcount_ctx*>(arg)->run_consumer();
    return nullptr;
}

extern "C" void* mthread_mc_eventcount_producer(void* arg) {
    static_cast<eventcount_ctx*>(arg)->run_producer();
    return nullptr;
}
#endif

bool run_once() noexcept {
#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    // Static storage avoids @llvm.memset for aggregate zero-init (unsupported by GenMC LLVM 19).
    static eventcount_ctx ctx;
#else
    eventcount_ctx ctx;
#endif

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    pthread_t consumer{};
    pthread_t producer{};
    if (pthread_create(&consumer, nullptr, mthread_mc_eventcount_consumer, &ctx) != 0) {
        std::abort();
    }
    if (pthread_create(&producer, nullptr, mthread_mc_eventcount_producer, &ctx) != 0) {
        std::abort();
    }
    (void)pthread_join(producer, nullptr);
    (void)pthread_join(consumer, nullptr);
#else
    std::thread consumer([&] { ctx.run_consumer(); });
    std::thread producer([&] { ctx.run_producer(); });
    producer.join();
    consumer.join();
#endif

    return ctx.observed_wakeup.load(std::memory_order_acquire);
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
