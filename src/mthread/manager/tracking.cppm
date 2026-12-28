module;
#include <mthread/macros.hpp>

export module mthread.manager:tracking;

import std;
import mthread.core;
import mthread.sync;
import mthread.exec;
#if MTHREAD_ENABLE_CORO
import mthread.coro;
#endif

namespace mthread::manager_detail {

enum class lifecycle_phase : std::uint8_t {
    open,
    closing,
    stopping,
    stopped,
};

struct tracking_counts {
    lifecycle_phase phase{lifecycle_phase::open};
    std::size_t in_flight{0};
#if MTHREAD_ENABLE_CORO
    std::size_t coro_runs{0};
#endif
};

#if MTHREAD_ENABLE_CORO
// Single-mutex scope registry guaranteeing linearizable registration vs. shutdown snapshot
// (prevents ARM64 Store-Buffering / Dekker TOCTOU between phase and scopes).
struct scope_registry {
    bool accepting{true};
    std::vector<async_scope_ref> scopes;
    std::size_t next_prune_size{8};

    [[nodiscard]] inline bool try_add_and_maybe_prune(async_scope_ref ref) {
        if (!accepting) {
            return false;
        }
        if (scopes.size() >= next_prune_size) {
            std::erase_if(scopes, [](const async_scope_ref& r) { return r.expired(); });
            next_prune_size = std::max<std::size_t>(8, scopes.size() * 2);
        }
        scopes.push_back(std::move(ref));
        return true;
    }

    // Once accepting becomes false under the registry mutex, scopes is never mutated again, so
    // callers may safely iterate the returned span without holding the lock or allocating.
    [[nodiscard]] inline std::span<const async_scope_ref> close_and_view() noexcept {
        accepting = false;
        return scopes;
    }
};
#endif

// Built strictly from public primitives (guarded, event, stop_source) to satisfy
// the Manual-Equivalence Rule. Lock ordering: counts -> idle_event, counts -> coro_idle
// (never reversed, never nested with each other).
struct manager_state {
    std::uint64_t owner_id{0};
    mutable guarded<tracking_counts> counts{};
    event idle_event{};
#if MTHREAD_ENABLE_CORO
    event coro_idle{};
    mutable guarded<scope_registry> scopes{};
#endif
    stop_source root_stop{};
    stop_source close_stop{};
    stop_source repeating_stop{};

    explicit inline manager_state(std::uint64_t id = 0) : owner_id(id) {
        idle_event.set();
#if MTHREAD_ENABLE_CORO
        coro_idle.set();
#endif
    }

    [[nodiscard]] inline bool try_enter_submit() noexcept {
        return counts.with([this](tracking_counts& c) {
            if (c.phase != lifecycle_phase::open) {
                return false;
            }
            if (c.in_flight == 0) {
                idle_event.reset();
            }
            ++c.in_flight;
            return true;
        });
    }

#if MTHREAD_ENABLE_CORO
    [[nodiscard]] inline bool try_enter_coro_submit() noexcept {
        return counts.with([this](tracking_counts& c) {
            if (c.phase != lifecycle_phase::open) {
                return false;
            }
            if (c.in_flight == 0) {
                idle_event.reset();
            }
            if (c.coro_runs == 0) {
                coro_idle.reset();
            }
            ++c.in_flight;
            ++c.coro_runs;
            return true;
        });
    }

    inline void leave_coro_run() noexcept {
        const bool ok_dec = counts.with([this](tracking_counts& c) {
            if (c.in_flight == 0 || c.coro_runs == 0) {
                return false;
            }
            --c.coro_runs;
            if (c.coro_runs == 0) {
                coro_idle.set();
            }
            --c.in_flight;
            if (c.in_flight == 0) {
                idle_event.set();
            }
            return true;
        });
        MTHREAD_REQUIRE(ok_dec);
    }

    [[nodiscard]] inline std::size_t snapshot_coro_runs() const noexcept {
        return counts.with([](const tracking_counts& c) { return c.coro_runs; });
    }

    [[nodiscard]] inline result<void> wait_coro_idle_in(deadline d, const stop_token& tok = {}) {
        for (;;) {
            if (counts.with([](const tracking_counts& c) { return c.coro_runs == 0; })) {
                return ok();
            }
            auto waited = coro_idle.await_in(d, tok);
            if (!waited) {
                if (counts.with([](const tracking_counts& c) { return c.coro_runs == 0; })) {
                    return ok();
                }
                return fail(waited.error());
            }
        }
    }
#endif

    [[nodiscard]] inline bool try_enter_repeating_tick() noexcept {
        if (repeating_stop.stop_requested()) {
            return false;
        }
        return counts.with([this](tracking_counts& c) {
            if (c.phase != lifecycle_phase::open || repeating_stop.stop_requested()) {
                return false;
            }
            if (c.in_flight == 0) {
                idle_event.reset();
            }
            ++c.in_flight;
            return true;
        });
    }

    inline void leave_task() noexcept {
        const bool ok_dec = counts.with([this](tracking_counts& c) {
            if (c.in_flight == 0) {
                return false;
            }
            --c.in_flight;
            if (c.in_flight == 0) {
                idle_event.set();
            }
            return true;
        });
        MTHREAD_REQUIRE(ok_dec);
    }

    [[nodiscard]] inline std::size_t snapshot_in_flight() const noexcept {
        return counts.with([](const tracking_counts& c) { return c.in_flight; });
    }

    [[nodiscard]] inline result<void> wait_idle_in(deadline d, const stop_token& tok = {}) {
        for (;;) {
            if (counts.with([](const tracking_counts& c) { return c.in_flight == 0; })) {
                return ok();
            }
            auto waited = idle_event.await_in(d, tok);
            if (!waited) {
                // Completion wins over timeout/cancellation if work drained concurrently.
                if (counts.with([](const tracking_counts& c) { return c.in_flight == 0; })) {
                    return ok();
                }
                return fail(waited.error());
            }
        }
    }
};

struct in_flight_guard {
    std::shared_ptr<manager_state> state;

    explicit inline in_flight_guard(std::shared_ptr<manager_state> s) noexcept
        : state(std::move(s)) {}

    inline ~in_flight_guard() noexcept { release(); }

    in_flight_guard(const in_flight_guard&) = delete;
    in_flight_guard& operator=(const in_flight_guard&) = delete;

    inline in_flight_guard(in_flight_guard&& other) noexcept : state(std::move(other.state)) {}

    inline in_flight_guard& operator=(in_flight_guard&& other) noexcept {
        if (this != &other) {
            release();
            state = std::move(other.state);
        }
        return *this;
    }

    inline void release() noexcept {
        if (state) {
            const auto st = std::move(state);
            st->leave_task();
        }
    }
};

template <typename T> struct is_mthread_result : std::false_type {};
template <typename T> struct is_mthread_result<result<T>> : std::true_type {};

template <typename T> struct unwrap_mthread_result {
    using type = T;
};
template <typename T> struct unwrap_mthread_result<result<T>> {
    using type = T;
};

template <typename Fn, typename... Args>
concept manager_invocable = std::constructible_from<std::decay_t<Fn>, Fn> &&
                            (std::constructible_from<std::decay_t<Args>, Args> && ...) &&
                            (std::invocable<std::decay_t<Fn>, stop_token, std::decay_t<Args>...> ||
                             std::invocable<std::decay_t<Fn>, std::decay_t<Args>...>);

template <typename Fn, typename... Args>
concept manager_repeating_invocable =
    std::constructible_from<std::decay_t<Fn>, Fn> &&
    (std::constructible_from<std::decay_t<Args>, Args> && ...) &&
    (std::invocable<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...> ||
     std::invocable<std::decay_t<Fn>&, std::decay_t<Args>&...>);

template <bool Valid, bool TakesStop, typename Fn, typename... Args> struct lazy_task_return {
    using type = void;
};
template <typename Fn, typename... Args> struct lazy_task_return<true, false, Fn, Args...> {
    using type = std::invoke_result_t<std::decay_t<Fn>, std::decay_t<Args>...>;
};
template <typename Fn, typename... Args> struct lazy_task_return<true, true, Fn, Args...> {
    using type = std::invoke_result_t<std::decay_t<Fn>, stop_token, std::decay_t<Args>...>;
};

template <bool TakesStop, typename Fn, typename... Args> struct lazy_repeating_return {
    using type = std::invoke_result_t<std::decay_t<Fn>&, std::decay_t<Args>&...>;
};
template <typename Fn, typename... Args> struct lazy_repeating_return<true, Fn, Args...> {
    using type = std::invoke_result_t<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...>;
};

template <typename Fn, typename... Args> struct invoke_meta {
    static constexpr bool takes_stop =
        std::invocable<std::decay_t<Fn>, stop_token, std::decay_t<Args>...>;
    static constexpr bool valid =
        takes_stop || std::invocable<std::decay_t<Fn>, std::decay_t<Args>...>;
    using raw_type = typename lazy_task_return<valid, takes_stop, Fn, Args...>::type;
    using safe_raw = std::conditional_t<std::is_reference_v<raw_type>, void, raw_type>;
    using value_type = std::remove_cv_t<typename unwrap_mthread_result<safe_raw>::type>;
};

template <typename Fn, typename... Args>
[[nodiscard]] inline auto make_tracked_wrapper(const std::shared_ptr<manager_state>& state, Fn&& fn,
                                               Args&&... args) {
    constexpr bool takes_stop = invoke_meta<Fn, Args...>::takes_stop;
    auto guard = in_flight_guard{state};
    auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
    auto bound_args = std::make_tuple(std::forward<Args>(args)...);
    auto root_tok = state->root_stop.token();

    if constexpr (takes_stop) {
        return [g = std::move(guard), f = std::move(bound_fn), a = std::move(bound_args),
                rt = std::move(root_tok)](const stop_token& task_tok) mutable {
            // Link task token and manager root token using public stop_source::link.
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
        return [g = std::move(guard), f = std::move(bound_fn),
                a = std::move(bound_args)]() mutable {
            return std::apply(
                [&](auto&... elems) { return std::invoke(std::move(f), std::move(elems)...); }, a);
        };
    }
}

template <typename Fn, typename... Args>
[[nodiscard]] inline auto make_repeating_wrapper(std::shared_ptr<manager_state> state, Fn&& fn,
                                                 Args&&... args) {
    constexpr bool takes_stop =
        std::invocable<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...>;
    using raw_ret = typename lazy_repeating_return<takes_stop, Fn, Args...>::type;
    static_assert(std::is_void_v<raw_ret> || std::same_as<raw_ret, result<void>>,
                  "manager::run_every callable must return void or result<void>");
    auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
    auto bound_args = std::make_tuple(std::forward<Args>(args)...);

    return [st = std::move(state), f = std::move(bound_fn),
            a = std::move(bound_args)](const stop_token& task_tok) mutable -> result<void> {
        if (!st->try_enter_repeating_tick()) {
            return fail(errc::cancelled);
        }
        in_flight_guard guard{st};
        if constexpr (takes_stop) {
            stop_source merged;
            merged.link(task_tok);
            merged.link(st->repeating_stop.token());
            merged.link(st->root_stop.token());
            if constexpr (std::same_as<raw_ret, result<void>>) {
                return std::apply(
                    [&](auto&... elems) { return std::invoke(f, merged.token(), elems...); }, a);
            } else {
                std::apply([&](auto&... elems) { std::invoke(f, merged.token(), elems...); }, a);
                return ok();
            }
        } else {
            if constexpr (std::same_as<raw_ret, result<void>>) {
                return std::apply([&](auto&... elems) { return std::invoke(f, elems...); }, a);
            } else {
                std::apply([&](auto&... elems) { std::invoke(f, elems...); }, a);
                return ok();
            }
        }
    };
}

} // namespace mthread::manager_detail
