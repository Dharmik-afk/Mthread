// Shared weak-memory litmus test for Chase-Lev work-stealing deque.
// Compiles under both GenMC (via python3 scripts/RunModelCheck.py --tool genmc)
// and standard C++ / ASan / CTest using the exact production header.

#if !defined(MTHREAD_MODEL_CHECK)
#define MTHREAD_MODEL_CHECK 1
#endif
#define MTHREAD_CHASE_LEV_STATIC_CAPACITY 8

#include "chase_lev.hpp"

#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdlib>

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
#include <pthread.h>
#else
#include <thread>
#endif

namespace {

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
// Keep the exhaustive GenMC state space tractable while covering push/pop,
// last-element pop-vs-steal, and concurrent 2-thief steal-vs-steal CAS races.
constexpr int k_num_items = 2;
constexpr int k_thief_iters = 2;
#else
constexpr int k_num_items = 4;
constexpr int k_thief_iters = k_num_items * 2;
#endif

struct chase_lev_ctx {
    mthread::exec::chase_lev_deque<int> dq;
    std::atomic<int> seen[k_num_items + 1];
    std::atomic<int> total_taken{0};
    std::atomic<bool> owner_done{false};

    void record(int item) noexcept {
        if (item < 1 || item > k_num_items) {
            std::abort();
        }
        const int prev =
            seen[static_cast<std::size_t>(item)].fetch_add(1, std::memory_order_relaxed);
        if (prev != 0) {
            std::abort(); // double execution
        }
        total_taken.fetch_add(1, std::memory_order_relaxed);
    }

    void run_thief() noexcept {
        for (int i = 0; i < k_thief_iters; ++i) {
            int val = 0;
            const auto res = dq.steal(val);
            if (res == mthread::exec::steal_result::value) {
                record(val);
            } else if (res == mthread::exec::steal_result::empty &&
                       owner_done.load(std::memory_order_acquire)) {
                break;
            }
        }
    }
};

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
extern "C" void* mthread_mc_chase_lev_thief(void* arg) {
    static_cast<chase_lev_ctx*>(arg)->run_thief();
    return nullptr;
}
#endif

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
// Namespace-scope storage avoids both @llvm.memset and __cxa_guard_acquire in GenMC v0.19.0.
chase_lev_ctx g_chase_lev_ctx;
#endif

bool run_once() noexcept {
#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    chase_lev_ctx& ctx = g_chase_lev_ctx;
#else
    chase_lev_ctx ctx;
#endif
    for (int id = 0; id <= k_num_items; ++id) {
        ctx.seen[static_cast<std::size_t>(id)].store(0, std::memory_order_relaxed);
    }

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    pthread_t thief1{};
    pthread_t thief2{};
    if (pthread_create(&thief1, nullptr, mthread_mc_chase_lev_thief, &ctx) != 0) {
        std::abort();
    }
    if (pthread_create(&thief2, nullptr, mthread_mc_chase_lev_thief, &ctx) != 0) {
        std::abort();
    }
#else
    std::thread thief1([&] { ctx.run_thief(); });
    std::thread thief2([&] { ctx.run_thief(); });
#endif

    for (int id = 1; id <= k_num_items; ++id) {
        if (!ctx.dq.push(id)) {
            std::abort();
        }
        if ((id % 2) == 0) {
            int val = 0;
            if (ctx.dq.pop(val)) {
                ctx.record(val);
            }
        }
    }

    int val = 0;
    while (ctx.dq.pop(val)) {
        ctx.record(val);
    }
    ctx.owner_done.store(true, std::memory_order_release);

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    (void)pthread_join(thief1, nullptr);
    (void)pthread_join(thief2, nullptr);
#else
    thief1.join();
    thief2.join();
#endif

    // Drain any element left if a thief aborted before owner finished.
    while (ctx.dq.pop(val)) {
        ctx.record(val);
    }

    if (ctx.total_taken.load(std::memory_order_relaxed) != k_num_items) {
        return false; // lost task
    }
    for (int id = 1; id <= k_num_items; ++id) {
        if (ctx.seen[static_cast<std::size_t>(id)].load(std::memory_order_relaxed) != 1) {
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
