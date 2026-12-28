// Shared weak-memory litmus test for lock-free SPSC ring indices.
// Compiles under both GenMC (via python3 scripts/RunModelCheck.py --tool genmc)
// and standard C++ / ASan / CTest using the exact production header.

#include "spsc_ring.hpp"

#include <atomic>
#include <cstddef>
#include <cstdlib>

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
#include <pthread.h>
#else
#include <thread>
#endif

namespace {

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
constexpr std::size_t k_cap = 2;
constexpr int k_items = 3;
constexpr int k_max_spins = 4;
#else
constexpr std::size_t k_cap = 3;
constexpr int k_items = 64;
#endif

struct spsc_ctx {
    mthread::sync::spsc_ring_indices ring;
    int slots[4]{};
    int consumed[k_items]{};
    int consumed_count{0};
    std::atomic<bool> producer_done{false};

    void run_consumer() noexcept {
#if defined(MTHREAD_GENMC_SINGLE_SHOT)
        int spins = 0;
        while (consumed_count < k_items && spins < k_max_spins) {
#else
        int spins = 0;
        while (consumed_count < k_items) {
#endif
            std::size_t slot = 0;
            std::size_t tail = 0;
            if (ring.try_begin_pop(slot, tail)) {
                spins = 0;
                const int val = slots[slot];
                ring.commit_pop(tail);
                if (val != consumed_count + 1) {
                    std::abort(); // FIFO order or payload visibility violated
                }
                consumed[consumed_count++] = val;
            } else {
                if (producer_done.load(std::memory_order_acquire)) {
                    // Drain any committed items after observing producer_done.
#if defined(MTHREAD_GENMC_SINGLE_SHOT)
                    if (ring.try_begin_pop(slot, tail)) {
#else
                    while (ring.try_begin_pop(slot, tail)) {
#endif
                        const int val = slots[slot];
                        ring.commit_pop(tail);
                        if (val != consumed_count + 1) {
                            std::abort();
                        }
                        consumed[consumed_count++] = val;
                    }
                    break;
                } else {
                    ++spins;
#if !defined(MTHREAD_GENMC_SINGLE_SHOT)
                    if (spins >= 64) {
                        std::this_thread::yield();
                        spins = 0;
                    }
#endif
                }
            }
        }
    }
};

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
spsc_ctx g_spsc_ctx;

extern "C" void* mthread_mc_spsc_consumer(void* arg) {
    static_cast<spsc_ctx*>(arg)->run_consumer();
    return nullptr;
}
#endif

bool run_once() noexcept {
#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    spsc_ctx& ctx = g_spsc_ctx;
#else
    spsc_ctx ctx;
#endif
    ctx.ring.init(k_cap);
    for (int& slot : ctx.slots) {
        slot = 0;
    }
    for (int& item : ctx.consumed) {
        item = 0;
    }
    ctx.consumed_count = 0;
    ctx.producer_done.store(false, std::memory_order_relaxed);

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    pthread_t consumer{};
    if (pthread_create(&consumer, nullptr, mthread_mc_spsc_consumer, &ctx) != 0) {
        std::abort();
    }
#else
    std::thread consumer([&] { ctx.run_consumer(); });
#endif

    for (int item = 1; item <= k_items; ++item) {
        std::size_t slot = 0;
        std::size_t head = 0;
        int spins = 0;
        while (!ctx.ring.try_begin_push(slot, head)) {
            ++spins;
#if defined(MTHREAD_GENMC_SINGLE_SHOT)
            if (spins >= k_max_spins) {
                (void)pthread_join(consumer, nullptr);
                return true;
            }
#else
            if (spins >= 64) {
                std::this_thread::yield();
                spins = 0;
            }
#endif
        }
        ctx.slots[slot] = item;
        ctx.ring.commit_push(head);
    }
    ctx.producer_done.store(true, std::memory_order_release);

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    (void)pthread_join(consumer, nullptr);
    // Bounded consumer spins may legitimately exit early under GenMC; validate FIFO prefix.
    for (int i = 0; i < ctx.consumed_count; ++i) {
        if (ctx.consumed[i] != i + 1) {
            return false;
        }
    }
    return true;
#else
    consumer.join();
    return ctx.consumed_count == k_items;
#endif
}

} // namespace

int main() {
#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    constexpr int iterations = 1;
#else
    constexpr int iterations = 200;
#endif
    for (int i = 0; i < iterations; ++i) {
        if (!run_once()) {
            return 1;
        }
    }
    return 0;
}
