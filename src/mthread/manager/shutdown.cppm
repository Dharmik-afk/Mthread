module;
#include <mthread/macros.hpp>

export module mthread.manager:shutdown;

import std;
import mthread.core;
import mthread.exec;
#if MTHREAD_ENABLE_CORO
import mthread.coro;
#endif
import :tracking;

namespace mthread::manager_detail {

[[nodiscard]] inline bool in_any_worker(const worker_pool& compute,
                                        const std::optional<worker_pool>& blocking) noexcept {
    return compute.in_worker() || (blocking.has_value() && blocking->in_worker());
}

[[nodiscard]] inline result<void> stop_manager(manager_state& state, worker_pool& compute,
                                               std::optional<worker_pool>& blocking) noexcept {
    // Request root_stop before marking stopping or signalling close_stop so concurrent
    // acquire_class_permit() callers never report errc::closed instead of errc::cancelled.
    (void)state.root_stop.request_stop();
    state.counts.with([](tracking_counts& c) {
        if (c.phase != lifecycle_phase::stopped) {
            c.phase = lifecycle_phase::stopping;
        }
    });
    (void)state.repeating_stop.request_stop();
    (void)state.close_stop.request_stop();
#if MTHREAD_ENABLE_CORO
    const std::span<const async_scope_ref> live_scopes =
        state.scopes.with([](scope_registry& reg) noexcept { return reg.close_and_view(); });
    for (const auto& sc : live_scopes) {
        sc.cancel_all();
    }
    if (in_any_worker(compute, blocking)) {
        // Defer pool stop if any coroutine work (scoped or direct run) is still live so
        // suspended coroutines keep workers available to unwind; external stop()/close()/~manager
        // finishes the join and pool stop.
        bool any_coro_live = state.snapshot_coro_runs() > 0;
        if (!any_coro_live) {
            for (const auto& sc : live_scopes) {
                if (!sc.is_idle()) {
                    any_coro_live = true;
                    break;
                }
            }
        }
        if (any_coro_live) {
            return ok();
        }
    } else {
        // Join-Before-Stop: join all live async_scopes AND direct coro_runs before pool stop.
        for (const auto& sc : live_scopes) {
            (void)sc.cancel_and_wait();
        }
        (void)state.wait_coro_idle_in(deadline::never());
    }
#endif
    auto res = compute.stop();
    if (blocking.has_value()) {
        auto b_res = blocking->stop();
        if (res && !b_res) {
            res = b_res;
        }
    }
    if (!in_any_worker(compute, blocking)) {
        state.counts.with([](tracking_counts& c) { c.phase = lifecycle_phase::stopped; });
    }
    return res;
}

[[nodiscard]] inline result<void> close_manager(manager_state& state, worker_pool& compute,
                                                std::optional<worker_pool>& blocking) {
    if (in_any_worker(compute, blocking)) {
        return fail(errc::misuse);
    }
    bool delegate_stop = false;
    state.counts.with([&](tracking_counts& c) {
        if (c.phase == lifecycle_phase::open) {
            c.phase = lifecycle_phase::closing;
        } else if (c.phase == lifecycle_phase::stopping) {
            delegate_stop = true;
        }
    });
    if (delegate_stop) {
        return stop_manager(state, compute, blocking);
    }
    (void)state.repeating_stop.request_stop();
    (void)state.close_stop.request_stop();
#if MTHREAD_ENABLE_CORO
    const std::span<const async_scope_ref> live_scopes =
        state.scopes.with([](scope_registry& reg) noexcept { return reg.close_and_view(); });
    for (const auto& sc : live_scopes) {
        sc.close();
    }
    // Note: close() waits on endless-loop scopes (e.g. accept loops); servers should use
    // shutdown_in(deadline) or stop().
    for (const auto& sc : live_scopes) {
        (void)sc.wait_idle_in(deadline::never());
    }
    (void)state.wait_coro_idle_in(deadline::never());
#endif
    auto res = compute.close();
    if (blocking.has_value()) {
        auto b_res = blocking->close();
        if (res && !b_res) {
            res = b_res;
        }
    }
    state.counts.with([](tracking_counts& c) { c.phase = lifecycle_phase::stopped; });
    return res;
}

[[nodiscard]] inline result<void> shutdown_manager_in(manager_state& state, worker_pool& compute,
                                                      std::optional<worker_pool>& blocking,
                                                      deadline d) {
    if (in_any_worker(compute, blocking)) {
        return fail(errc::misuse);
    }
    bool already_stopping = false;
    state.counts.with([&](tracking_counts& c) {
        if (c.phase == lifecycle_phase::open) {
            c.phase = lifecycle_phase::closing;
        } else if (c.phase == lifecycle_phase::stopping || c.phase == lifecycle_phase::stopped) {
            already_stopping = true;
        }
    });
    (void)state.repeating_stop.request_stop();
    (void)state.close_stop.request_stop();
    if (already_stopping) {
        return stop_manager(state, compute, blocking);
    }

#if MTHREAD_ENABLE_CORO
    const std::span<const async_scope_ref> live_scopes =
        state.scopes.with([](scope_registry& reg) noexcept { return reg.close_and_view(); });
    for (const auto& sc : live_scopes) {
        sc.close();
    }
#endif

    auto wait_res = state.wait_idle_in(d, state.root_stop.token());
#if MTHREAD_ENABLE_CORO
    if (wait_res) {
        wait_res = state.wait_coro_idle_in(d, state.root_stop.token());
    }
    if (wait_res) {
        for (const auto& sc : live_scopes) {
            wait_res = sc.wait_idle_in(d);
            if (!wait_res) {
                break;
            }
        }
    }
#endif
    if (wait_res) {
        auto close_res = compute.close();
        if (blocking.has_value()) {
            auto b_res = blocking->close();
            if (close_res && !b_res) {
                close_res = b_res;
            }
        }
        state.counts.with([](tracking_counts& c) { c.phase = lifecycle_phase::stopped; });
        return close_res;
    }

    (void)stop_manager(state, compute, blocking);
    return fail(wait_res.error());
}

} // namespace mthread::manager_detail
