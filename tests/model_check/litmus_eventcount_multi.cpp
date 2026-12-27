// Shared weak-memory litmus test for two-phase lock-free eventcount with 2 concurrent consumers.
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

struct eventcount_multi_ctx {
    mthread::exec::eventcount ec{};
    std::atomic<int> work_ready{0};
    std::atomic<int> woken_count{0};

    void run_consumer() noexcept {
        const std::uint64_t epoch = ec.prepare_wait();
        if (work_ready.load(std::memory_order_acquire) != 0) {
            ec.cancel_wait();
            woken_count.fetch_add(1, std::memory_order_release);
            return;
        }
        while (!ec.epoch_changed(epoch)) {
            if (work_ready.load(std::memory_order_acquire) != 0 && !ec.epoch_changed(epoch)) {
                mc_yield();
            }
        }
        ec.finish_wait();
        woken_count.fetch_add(1, std::memory_order_release);
    }

    void run_producer() noexcept {
        work_ready.store(1, std::memory_order_release);
        ec.notify_signal();
    }
};

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
extern "C" void* mthread_mc_eventcount_multi_consumer(void* arg) {
    static_cast<eventcount_multi_ctx*>(arg)->run_consumer();
    return nullptr;
}

extern "C" void* mthread_mc_eventcount_multi_producer(void* arg) {
    static_cast<eventcount_multi_ctx*>(arg)->run_producer();
    return nullptr;
}
#endif

bool run_once() noexcept {
#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    // Static storage avoids @llvm.memset for aggregate zero-init (unsupported by GenMC LLVM 19).
    static eventcount_multi_ctx ctx;
#else
    eventcount_multi_ctx ctx;
#endif

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    pthread_t c1{};
    pthread_t c2{};
    pthread_t producer{};
    if (pthread_create(&c1, nullptr, mthread_mc_eventcount_multi_consumer, &ctx) != 0) {
        std::abort();
    }
    if (pthread_create(&c2, nullptr, mthread_mc_eventcount_multi_consumer, &ctx) != 0) {
        std::abort();
    }
    if (pthread_create(&producer, nullptr, mthread_mc_eventcount_multi_producer, &ctx) != 0) {
        std::abort();
    }
    (void)pthread_join(producer, nullptr);
    (void)pthread_join(c1, nullptr);
    (void)pthread_join(c2, nullptr);
#else
    std::thread c1([&] { ctx.run_consumer(); });
    std::thread c2([&] { ctx.run_consumer(); });
    std::thread producer([&] { ctx.run_producer(); });
    producer.join();
    c1.join();
    c2.join();
#endif

    return ctx.woken_count.load(std::memory_order_acquire) == 2;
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
