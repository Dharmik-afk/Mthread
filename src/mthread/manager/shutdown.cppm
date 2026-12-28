module;
#include <mthread/macros.hpp>

export module mthread.manager:shutdown;

import std;
import mthread.core;
import mthread.exec;
import :tracking;

namespace mthread::manager_detail {

[[nodiscard]] inline bool in_any_worker(const worker_pool& compute,
                                        const std::optional<worker_pool>& blocking) noexcept {
    return compute.in_worker() || (blocking.has_value() && blocking->in_worker());
}

[[nodiscard]] inline result<void> close_manager(manager_state& state, worker_pool& compute,
                                                std::optional<worker_pool>& blocking) {
    if (in_any_worker(compute, blocking)) {
        return fail(errc::misuse);
    }
    state.counts.with([](tracking_counts& c) {
        if (c.phase == lifecycle_phase::open) {
            c.phase = lifecycle_phase::closing;
        }
    });
    (void)state.repeating_stop.request_stop();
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

[[nodiscard]] inline result<void> stop_manager(manager_state& state, worker_pool& compute,
                                               std::optional<worker_pool>& blocking) noexcept {
    state.counts.with([](tracking_counts& c) {
        if (c.phase != lifecycle_phase::stopped) {
            c.phase = lifecycle_phase::stopping;
        }
    });
    (void)state.repeating_stop.request_stop();
    (void)state.root_stop.request_stop();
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
    if (already_stopping) {
        return stop_manager(state, compute, blocking);
    }

    auto wait_res = state.wait_idle_in(d, state.root_stop.token());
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
