module;
#include <mthread/macros.hpp>

export module mthread.coro:sync_wait;

import std;
import mthread.core;
import mthread.exec;
import :co_task;

namespace mthread::coro_detail {

template <typename T> struct sync_wait_state {
    std::mutex mtx;
    std::condition_variable cv;
    bool done{false};
    result<T> outcome{fail(errc::misuse)};
    typename co_task<T>::handle_type handle{nullptr};

    static inline void on_complete(void* raw) noexcept {
        auto* self = static_cast<sync_wait_state*>(raw);
        auto h = std::exchange(self->handle, nullptr);
        result<T> res = fail(errc::misuse);
        if (h) {
            res = std::move(h.promise().outcome);
            h.destroy();
        }
        {
            std::scoped_lock lk(self->mtx);
            self->outcome = std::move(res);
            self->done = true;
            // Notify under lock so the waiter cannot exit and destroy `cv` before broadcast ends.
            self->cv.notify_all();
        }
    }
};

} // namespace mthread::coro_detail

export namespace mthread {

template <typename T>
[[nodiscard]] result<T> sync_wait_in(deadline d, co_task<T> task, const stop_token& tok = {}) {
    if (task.allocation_failed()) {
        return fail(errc::resource_exhausted);
    }
    MTHREAD_REQUIRE(task.valid());
    auto h = task.release_handle();
    auto& p = h.promise();

    // Prevent self-blocking deadlock when called from a worker on the task's bound scheduler.
    if (p.ctx.sched.in_this_scheduler()) {
        h.destroy();
        return fail(errc::misuse);
    }

    stop_source linked_stop;
    if (tok.valid()) {
        linked_stop.link(tok);
    }
    if (p.ctx.tok.valid()) {
        linked_stop.link(p.ctx.tok);
    }
    p.ctx.tok = linked_stop.token();

    coro_detail::sync_wait_state<T> state;
    state.handle = h;
    p.on_complete = &coro_detail::sync_wait_state<T>::on_complete;
    p.on_complete_arg = &state;

    // Kick off execution synchronously on caller thread (symmetric transfer through ready chain).
    h.resume();

    // Wait on condvar if suspended on another thread / timer / async event.
    // Note: stop_waiter wakes cv immediately on cancellation without allocating a stop_hook.
    const stop_token linked_tok = linked_stop.token();
    stop_waiter sw;
    sw.ctx = &state;
    sw.callback = [](stop_waiter* w) noexcept {
        auto* st = static_cast<coro_detail::sync_wait_state<T>*>(w->ctx);
        std::scoped_lock lk(st->mtx);
        st->cv.notify_all();
    };
    const bool sw_reg = register_stop_waiter(linked_tok, sw);

    std::optional<error> early_err;
    {
        std::unique_lock lk(state.mtx);
        while (!state.done) {
            if (linked_tok.requested()) {
                early_err = errc::cancelled;
                break;
            }
            if (d.when() == time_point::max()) {
                state.cv.wait(lk);
                continue;
            }
            const auto now = clock::now();
            if (now >= d.when()) {
                early_err = errc::timed_out;
                break;
            }
            // Cap wait slice to <= 24h for Android Bionic pthread_cond_timedwait safety.
            const auto slice = std::min(d.when() - now, duration{std::chrono::hours{24}});
            (void)state.cv.wait_for(lk, slice);
        }
    }
    if (sw_reg) {
        unregister_stop_waiter(linked_tok, sw);
    }

    if (early_err.has_value()) {
        // Request stop and wait for the coroutine frame to unwind before returning so the
        // stack-allocated sync_wait_state never dangles under ASan.
        (void)linked_stop.request_stop();
        std::unique_lock lk(state.mtx);
        state.cv.wait(lk, [&] { return state.done; });
        // Completion wins over cancellation; cancellation beats timeout.
        // Preserve non-cancelled errors produced by the task rather than masking them.
        if (state.outcome.has_value() || state.outcome.error() != errc::cancelled) {
            return std::move(state.outcome);
        }
        if (linked_tok.requested() && *early_err == errc::cancelled) {
            return fail(errc::cancelled);
        }
        if (tok.requested() || (p.ctx.tok.valid() && p.ctx.tok.requested())) {
            return fail(errc::cancelled);
        }
        return fail(*early_err);
    }

    return std::move(state.outcome);
}

template <typename T>
[[nodiscard]] result<T> sync_wait(co_task<T> task, const stop_token& tok = {}) {
    return sync_wait_in(deadline::never(), std::move(task), tok);
}

} // namespace mthread
