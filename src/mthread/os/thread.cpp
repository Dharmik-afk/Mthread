module;
#include <mthread/macros.hpp>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#endif

module mthread.os;

import std;
import mthread.fn;

namespace mthread::os {

namespace {

std::atomic<int> g_spawn_failure_countdown{-1};

[[nodiscard]] bool should_inject_spawn_failure() noexcept {
    int cur = g_spawn_failure_countdown.load(std::memory_order_acquire);
    while (cur >= 0) {
        if (cur == 0) {
            return true;
        }
        if (g_spawn_failure_countdown.compare_exchange_weak(cur, cur - 1, std::memory_order_acq_rel,
                                                            std::memory_order_acquire)) {
            return false;
        }
    }
    return false;
}

struct thread_payload {
    fn::unique_fn<void() noexcept> fn;
};

#if defined(_WIN32)
unsigned __stdcall os_thread_trampoline(void* arg) noexcept {
    auto* payload = static_cast<thread_payload*>(arg);
    auto fn = std::move(payload->fn);
    delete payload;
    if (fn) {
        fn();
    }
    return 0;
}
#else
void* os_thread_trampoline(void* arg) noexcept {
    auto* payload = static_cast<thread_payload*>(arg);
    auto fn = std::move(payload->fn);
    delete payload;
    if (fn) {
        fn();
    }
    return nullptr;
}
#endif

} // namespace

struct os_thread::impl {
#if defined(_WIN32)
    HANDLE handle{nullptr};
    unsigned tid{0};
#else
    pthread_t handle{};
#endif
};

void set_spawn_failure_countdown_for_test(int successes_before_failure) noexcept {
    g_spawn_failure_countdown.store(successes_before_failure, std::memory_order_release);
}

os_thread::~os_thread() {
    reset();
}

bool os_thread::is_current_thread() const noexcept {
    if (impl_ == nullptr) {
        return false;
    }
#if defined(_WIN32)
    return impl_->tid == GetCurrentThreadId();
#else
    return pthread_equal(impl_->handle, pthread_self()) != 0;
#endif
}

bool os_thread::start(fn::unique_fn<void() noexcept> fn) noexcept {
    if (should_inject_spawn_failure()) {
        return false;
    }

    auto* payload = new (std::nothrow) thread_payload{.fn = std::move(fn)};
    if (payload == nullptr) {
        return false;
    }

    auto* created = new (std::nothrow) impl{};
    if (created == nullptr) {
        delete payload;
        return false;
    }

#if defined(_WIN32)
    unsigned tid = 0;
    const std::uintptr_t raw_handle =
        _beginthreadex(nullptr, 0, &os_thread_trampoline, payload, 0, &tid);
    if (raw_handle == 0) {
        delete created;
        delete payload;
        return false;
    }
    created->handle = reinterpret_cast<HANDLE>(raw_handle);
    created->tid = tid;
#else
    const int rc = pthread_create(&created->handle, nullptr, &os_thread_trampoline, payload);
    if (rc != 0) {
        delete created;
        delete payload;
        return false;
    }
#endif

    reset();
    impl_ = created;
    return true;
}

void os_thread::join() noexcept {
    if (impl_ == nullptr) {
        return;
    }
    // mthread_os sits below mthread_core, so abort directly instead of calling MTHREAD_REQUIRE.
    if (is_current_thread()) {
        std::abort();
    }
    auto* state = std::exchange(impl_, nullptr);
#if defined(_WIN32)
    (void)WaitForSingleObject(state->handle, INFINITE);
    (void)CloseHandle(state->handle);
#else
    (void)pthread_join(state->handle, nullptr);
#endif
    delete state;
}

void os_thread::detach() noexcept {
    if (impl_ == nullptr) {
        return;
    }
    auto* state = std::exchange(impl_, nullptr);
#if defined(_WIN32)
    (void)CloseHandle(state->handle);
#else
    (void)pthread_detach(state->handle);
#endif
    delete state;
}

void os_thread::reset() noexcept {
    if (impl_ == nullptr) {
        return;
    }
    if (is_current_thread()) {
        detach();
    } else {
        join();
    }
}

} // namespace mthread::os
