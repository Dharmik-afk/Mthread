module;
#include <mthread/macros.hpp>

export module mthread.manager:admission;

import std;
import mthread.core;
import mthread.sync;
import :tracking;

namespace mthread::manager_detail {

[[nodiscard]] MTHREAD_MANAGER_API std::uint64_t next_manager_owner_id() noexcept;

} // namespace mthread::manager_detail

export namespace mthread {

class manager;

// Copyable concurrency-cap token backed by mthread::limit; valid only for the issuing manager.
class task_class {
public:
    inline task_class() noexcept = default;
    inline task_class(const task_class&) noexcept = default;
    inline task_class& operator=(const task_class&) noexcept = default;
    inline task_class(task_class&&) noexcept = default;
    inline task_class& operator=(task_class&&) noexcept = default;

    [[nodiscard]] inline bool valid() const noexcept { return sem_ != nullptr && owner_id_ != 0; }

private:
    friend class manager;

    inline task_class(std::shared_ptr<limit> sem, std::uint64_t owner_id) noexcept
        : sem_(std::move(sem)), owner_id_(owner_id) {}

    std::shared_ptr<limit> sem_;
    std::uint64_t owner_id_{0};
};

} // namespace mthread

namespace mthread::manager_detail {

[[nodiscard]] inline result<limit_guard>
acquire_class_permit(manager_state& state, const std::shared_ptr<limit>& sem, std::uint64_t cls_id,
                     deadline d, bool try_only, bool in_worker, const stop_token& caller_tok = {}) {
    if (!sem || cls_id == 0 || cls_id != state.owner_id) {
        return fail(errc::misuse);
    }
    if (!try_only && in_worker) {
        return fail(errc::misuse);
    }
    if (!try_only && (caller_tok.requested() || state.root_stop.stop_requested())) {
        return fail(errc::cancelled);
    }
    const bool is_open = state.counts.with(
        [](const tracking_counts& c) { return c.phase == lifecycle_phase::open; });
    if (!is_open || state.close_stop.stop_requested()) {
        return fail(errc::closed);
    }
    if (try_only) {
        auto g = sem->try_hold();
        if (!g) {
            return fail(errc::would_block);
        }
        return ok(std::move(*g));
    }

    stop_source merged;
    merged.link(state.root_stop.token());
    merged.link(state.close_stop.token());
    if (caller_tok.valid()) {
        merged.link(caller_tok);
    }
    auto res = sem->hold_in(d, merged.token());
    // Strict failure precedence: cancelled > closed > timed_out. Re-check even when hold_in()
    // acquired a permit so a concurrent stop()/close()/caller cancel never slips through.
    if (caller_tok.requested() || state.root_stop.stop_requested()) {
        return fail(errc::cancelled);
    }
    const bool still_open = state.counts.with(
        [](const tracking_counts& c) { return c.phase == lifecycle_phase::open; });
    if (!still_open || state.close_stop.stop_requested()) {
        return fail(errc::closed);
    }
    return res;
}

template <typename Fn, typename... Args>
[[nodiscard]] inline auto make_admitted_wrapper(const std::shared_ptr<manager_state>& state,
                                                limit_guard permit, Fn&& fn, Args&&... args) {
    constexpr bool takes_stop = invoke_meta<Fn, Args...>::takes_stop;
    auto guard = in_flight_guard{state};
    auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
    auto bound_args = std::make_tuple(std::forward<Args>(args)...);
    auto root_tok = state->root_stop.token();

    if constexpr (takes_stop) {
        return [g = std::move(guard), p = std::move(permit), f = std::move(bound_fn),
                a = std::move(bound_args),
                rt = std::move(root_tok)](const stop_token& task_tok) mutable {
            stop_source merged;
            merged.link(task_tok);
            merged.link(rt);
            return std::apply(
                [&](auto&... elems) {
                    return std::invoke(std::move(f), merged.token(), std::move(elems)...);
                },
                a);
        };
    } else {
        return [g = std::move(guard), p = std::move(permit), f = std::move(bound_fn),
                a = std::move(bound_args)]() mutable {
            return std::apply(
                [&](auto&... elems) { return std::invoke(std::move(f), std::move(elems)...); }, a);
        };
    }
}

} // namespace mthread::manager_detail
