module;
#include <mthread/macros.hpp>

export module mthread.manager:coro;

import std;
import mthread.core;
import mthread.sync;
import mthread.exec;
import mthread.coro;
import :tracking;

namespace mthread::manager_detail {

struct coro_run_guard {
    std::shared_ptr<manager_state> state;

    explicit inline coro_run_guard(std::shared_ptr<manager_state> s) noexcept
        : state(std::move(s)) {}

    inline ~coro_run_guard() noexcept { release(); }

    coro_run_guard(const coro_run_guard&) = delete;
    coro_run_guard& operator=(const coro_run_guard&) = delete;

    inline coro_run_guard(coro_run_guard&& other) noexcept : state(std::move(other.state)) {}

    inline coro_run_guard& operator=(coro_run_guard&& other) noexcept {
        if (this != &other) {
            release();
            state = std::move(other.state);
        }
        return *this;
    }

    inline void release() noexcept {
        if (state) {
            auto st = std::move(state);
            st->leave_coro_run();
        }
    }
};

template <typename T> struct manager_coro_driver {
    coro_run_guard guard;
    task_completer<T> completer;
    stop_source merged_stop{};
    typename co_task<T>::handle_type handle{nullptr};

    static inline void on_complete(void* raw) noexcept {
        auto* self = static_cast<manager_coro_driver*>(raw);
        // Move completer & guard to stack locals, destroy coroutine frame FIRST,
        // then fulfill completer and release guard last so wait_idle() implies t.done().
        auto g = std::move(self->guard);
        auto comp = std::move(self->completer);
        auto h = std::exchange(self->handle, nullptr);
        result<T> res = fail(errc::cancelled);
        if (h) {
            res = std::move(h.promise().outcome);
            h.destroy();
        }
        delete self;
        comp.set_result(std::move(res));
        g.release();
    }

    static inline void start_thunk(void* raw, bool dropped) noexcept {
        auto* self = static_cast<manager_coro_driver*>(raw);
        if (dropped || !self->completer.begin()) {
            auto g = std::move(self->guard);
            auto comp = std::move(self->completer);
            auto h = std::exchange(self->handle, nullptr);
            if (h) {
                h.destroy();
            }
            delete self;
            comp.set_error(errc::cancelled);
            g.release();
            return;
        }
        self->handle.resume();
    }
};

template <typename T>
[[nodiscard]] inline task<T> make_manager_coro_task(const std::shared_ptr<manager_state>& state,
                                                    worker_pool& compute, priority prio,
                                                    co_task<T> body) {
    if (body.allocation_failed()) {
        return task<T>::failed(errc::resource_exhausted);
    }
    MTHREAD_REQUIRE(body.valid());
    if (!state->try_enter_coro_submit()) {
        return task<T>::failed(errc::closed);
    }

    auto [tsk, comp] = make_task_pair<T>();
    auto* driver = new (std::nothrow) manager_coro_driver<T>{
        .guard = coro_run_guard{state},
        .completer = std::move(comp),
        .handle = body.release_handle(),
    };
    if (driver == nullptr) {
        state->leave_coro_run();
        return task<T>::failed(errc::resource_exhausted);
    }

    driver->merged_stop.link(driver->completer.token());
    driver->merged_stop.link(state->root_stop.token());

    auto sched = coro_scheduler::from_pool(compute);
    auto& p = driver->handle.promise();
    p.ctx.tok = driver->merged_stop.token();
    p.ctx.sched = sched;
    p.ctx.prio = prio;
    p.on_complete = &manager_coro_driver<T>::on_complete;
    p.on_complete_arg = driver;

    auto res = sched.post(prio, &manager_coro_driver<T>::start_thunk, driver);
    if (!res) {
        auto g = std::move(driver->guard);
        auto c = std::move(driver->completer);
        auto h = std::exchange(driver->handle, nullptr);
        delete driver;
        if (h) {
            h.destroy();
        }
        c.set_error(res.error());
        g.release();
        return std::move(tsk);
    }
    return std::move(tsk);
}

[[nodiscard]] inline ::mthread::strand make_manager_strand(worker_pool& compute) {
    return ::mthread::strand{compute};
}

[[nodiscard]] inline ::mthread::async_scope
make_manager_async_scope(const std::shared_ptr<manager_state>& state, worker_pool& compute) {
    ::mthread::async_scope sc{compute, state->root_stop.token()};
    const bool registered = state->scopes.with(
        [&](scope_registry& reg) { return reg.try_add_and_maybe_prune(sc.ref()); });
    if (!registered) {
        sc.close();
    }
    return sc;
}

} // namespace mthread::manager_detail
