// Shared weak-memory litmus test for lock-free oneshot state machine.
// Compiles under both GenMC (via python3 scripts/RunModelCheck.py --tool genmc)
// and standard C++ / ASan / CTest using the exact production header.

#include "oneshot_ctrl.hpp"

#include <atomic>
#include <cstdlib>

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
#include <pthread.h>
#else
#include <thread>
#endif

namespace {

struct oneshot_ctx {
    mthread::sync::oneshot_ctrl ctrl;
    int payload{0};
    mthread::sync::oneshot_op put_res{mthread::sync::oneshot_op::would_block};
    mthread::sync::oneshot_op take_res{mthread::sync::oneshot_op::would_block};
    int taken_value{0};

    void run_receiver() noexcept {
        take_res = ctrl.try_begin_take();
        if (take_res == mthread::sync::oneshot_op::ok) {
            taken_value = payload;
            if (taken_value != 42) {
                std::abort(); // value visibility violated
            }
        }
        ctrl.close();
    }
};

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
oneshot_ctx g_oneshot_ctx;

extern "C" void* mthread_mc_oneshot_receiver(void* arg) {
    static_cast<oneshot_ctx*>(arg)->run_receiver();
    return nullptr;
}
#endif

bool run_once() noexcept {
#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    oneshot_ctx& ctx = g_oneshot_ctx;
#else
    oneshot_ctx ctx;
#endif
    ctx.ctrl.reset();
    ctx.payload = 0;
    ctx.put_res = mthread::sync::oneshot_op::would_block;
    ctx.take_res = mthread::sync::oneshot_op::would_block;
    ctx.taken_value = 0;

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    pthread_t rx{};
    if (pthread_create(&rx, nullptr, mthread_mc_oneshot_receiver, &ctx) != 0) {
        std::abort();
    }
#else
    std::thread rx([&] { ctx.run_receiver(); });
#endif

    ctx.put_res = ctx.ctrl.try_begin_put();
    if (ctx.put_res == mthread::sync::oneshot_op::ok) {
        ctx.payload = 42;
        ctx.ctrl.commit_put();
        // Second put must fail with would_block or closed, never ok.
        if (ctx.ctrl.try_begin_put() == mthread::sync::oneshot_op::ok) {
            std::abort();
        }
    }
    ctx.ctrl.close();

#if defined(MTHREAD_GENMC_SINGLE_SHOT)
    (void)pthread_join(rx, nullptr);
#else
    rx.join();
#endif

    // If put succeeded and receiver missed it before closing, receiver must still observe ready.
    if (ctx.put_res == mthread::sync::oneshot_op::ok &&
        ctx.take_res != mthread::sync::oneshot_op::ok) {
        if (ctx.ctrl.try_begin_take() != mthread::sync::oneshot_op::ok || ctx.payload != 42) {
            return false;
        }
    }
    if (ctx.take_res == mthread::sync::oneshot_op::ok) {
        if (ctx.put_res != mthread::sync::oneshot_op::ok || ctx.taken_value != 42) {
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
    constexpr int iterations = 500;
#endif
    for (int i = 0; i < iterations; ++i) {
        if (!run_once()) {
            return 1;
        }
    }
    return 0;
}
