module;
#include <mthread/macros.hpp>

module mthread.coro;

import std;

namespace {

thread_local int g_drop_thunk_suppress_depth = 0;

// Per-thread guard suppressing drop_safe_thunk callbacks during a rejected post()/post_at()
// call so coro_scheduler never invokes fn(arg, true) when returning an error.
struct suppress_drop_guard {
    suppress_drop_guard() noexcept { ++g_drop_thunk_suppress_depth; }
    ~suppress_drop_guard() noexcept { --g_drop_thunk_suppress_depth; }

    suppress_drop_guard(const suppress_drop_guard&) = delete;
    suppress_drop_guard& operator=(const suppress_drop_guard&) = delete;
};

// RAII drop-safe wrapper placed inside worker_pool's unique_fn so dropped items still invoke
// fn(arg, true) when worker_pool::stop() deletes queued work without executing it.
struct drop_safe_thunk {
    mthread::coro_scheduler::thunk_t fn{nullptr};
    void* arg{nullptr};

    drop_safe_thunk(mthread::coro_scheduler::thunk_t f, void* a) noexcept : fn(f), arg(a) {}

    ~drop_safe_thunk() noexcept {
        if (fn != nullptr) {
            const auto f = std::exchange(fn, nullptr);
            if (g_drop_thunk_suppress_depth == 0) {
                f(arg, true);
            }
        }
    }

    drop_safe_thunk(const drop_safe_thunk&) = delete;
    drop_safe_thunk& operator=(const drop_safe_thunk&) = delete;

    drop_safe_thunk(drop_safe_thunk&& other) noexcept
        : fn(std::exchange(other.fn, nullptr)), arg(std::exchange(other.arg, nullptr)) {}

    drop_safe_thunk& operator=(drop_safe_thunk&& other) noexcept {
        if (this != &other) {
            if (fn != nullptr) {
                const auto f = std::exchange(fn, nullptr);
                if (g_drop_thunk_suppress_depth == 0) {
                    f(arg, true);
                }
            }
            fn = std::exchange(other.fn, nullptr);
            arg = std::exchange(other.arg, nullptr);
        }
        return *this;
    }

    void operator()() noexcept {
        if (fn != nullptr) {
            const auto f = std::exchange(fn, nullptr);
            f(arg, false);
        }
    }
};

} // namespace

namespace mthread::abi {

int coro_abi_version() noexcept {
    return (MTHREAD_VERSION_MAJOR * 10000) + (MTHREAD_VERSION_MINOR * 100) + MTHREAD_VERSION_PATCH;
}

} // namespace mthread::abi

namespace mthread {

coro_scheduler coro_scheduler::from_pool(worker_pool& pool) noexcept {
    auto sched_fn = [](void* ctx, priority prio, thunk_t fn, void* arg) noexcept -> result<void> {
        auto* p = static_cast<worker_pool*>(ctx);
        if (p == nullptr) {
            return fail(errc::closed);
        }
#if !MTHREAD_NO_EXCEPTIONS
        try {
            suppress_drop_guard suppress;
            return p->post(prio, drop_safe_thunk{fn, arg});
        } catch (...) {
            return fail(errc::resource_exhausted);
        }
#else
        suppress_drop_guard suppress;
        return p->post(prio, drop_safe_thunk{fn, arg});
#endif
    };
    auto sched_at_fn = [](void* ctx, time_point when, priority prio, thunk_t fn,
                          void* arg) noexcept -> result<void> {
        auto* p = static_cast<worker_pool*>(ctx);
        if (p == nullptr) {
            return fail(errc::closed);
        }
#if !MTHREAD_NO_EXCEPTIONS
        try {
            suppress_drop_guard suppress;
            return p->post_at(when, prio, drop_safe_thunk{fn, arg});
        } catch (...) {
            return fail(errc::resource_exhausted);
        }
#else
        suppress_drop_guard suppress;
        return p->post_at(when, prio, drop_safe_thunk{fn, arg});
#endif
    };
    auto in_fn = [](void* ctx) noexcept -> bool {
        auto* p = static_cast<worker_pool*>(ctx);
        return p != nullptr && p->in_worker();
    };
    return coro_scheduler{
        .ctx = &pool,
        .schedule = sched_fn,
        .schedule_at = sched_at_fn,
        .in_scheduler = in_fn,
    };
}

} // namespace mthread
