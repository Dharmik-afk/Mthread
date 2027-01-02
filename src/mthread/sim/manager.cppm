module;
#include <mthread/macros.hpp>

export module mthread.sim:manager;

import std;
import mthread.core;
import mthread.exec;
#if MTHREAD_ENABLE_CORO
import mthread.coro;
#endif
import :clock;
import :faults;
import :scheduler;

namespace mthread::sim_manager_detail {

enum class sim_lifecycle_phase : std::uint8_t {
    open,
    closing,
    stopping,
    closed,
};

struct sim_class_state {
    std::size_t max_concurrent{1};
    std::size_t in_use{0};
};

#if MTHREAD_ENABLE_CORO
struct sim_scope_registry {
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

    // Once accepting becomes false, scopes is never mutated again, so the span remains valid and
    // zero-allocation across repeated stop()/close()/shutdown_in() calls.
    [[nodiscard]] inline std::span<const async_scope_ref> close_and_view() noexcept {
        accepting = false;
        return scopes;
    }
};
#endif

struct sim_manager_state {
    explicit inline sim_manager_state(std::uint64_t id) noexcept : owner_id(id) {}

    std::uint64_t owner_id{0};
    std::size_t in_flight{0};
#if MTHREAD_ENABLE_CORO
    std::size_t coro_runs{0};
    sim_scope_registry scopes{};
    std::weak_ptr<sim_detail::sim_scheduler_state> sched_ref{};
#endif
    sim_lifecycle_phase phase{sim_lifecycle_phase::open};
    stop_source root_stop{};
    stop_source close_stop{};
    stop_source repeating_stop{};
};

template <typename Rep, typename Period>
[[nodiscard]] inline duration
saturating_to_duration(std::chrono::duration<Rep, Period> d) noexcept {
    using src_dur = std::chrono::duration<Rep, Period>;
    if (d <= src_dur::zero()) {
        return duration::zero();
    }
    if constexpr (std::is_floating_point_v<Rep>) {
        using ld_ns = std::chrono::duration<long double, std::nano>;
        constexpr long double max_safe_ns = 9223372036854774784.0L;
        const long double ns = std::chrono::duration_cast<ld_ns>(d).count();
        if (!(ns < max_safe_ns)) {
            return duration::max();
        }
        return duration{static_cast<duration::rep>(ns)};
    } else {
        using ratio = std::ratio_divide<Period, std::nano>;
        using umax = std::uintmax_t;
        constexpr umax max_ns_u = static_cast<umax>(duration::max().count());
        constexpr umax num = static_cast<umax>(ratio::num);
        constexpr umax den = static_cast<umax>(ratio::den);
        const umax raw = static_cast<umax>(d.count());
#if defined(__SIZEOF_INT128__)
        __extension__ using u128 = unsigned __int128;
        const u128 whole = static_cast<u128>(raw) / static_cast<u128>(den);
        if (whole > static_cast<u128>(max_ns_u) / static_cast<u128>(num)) {
            return duration::max();
        }
        const u128 rem = static_cast<u128>(raw) % static_cast<u128>(den);
        const u128 whole_ns = whole * static_cast<u128>(num);
        const u128 rem_ns = (rem * static_cast<u128>(num)) / static_cast<u128>(den);
        if (rem_ns >= static_cast<u128>(max_ns_u) - whole_ns) {
            return duration::max();
        }
        return duration{static_cast<duration::rep>(whole_ns + rem_ns)};
#else
        const umax whole = raw / den;
        if (whole > max_ns_u / num) {
            return duration::max();
        }
        const umax whole_ns = whole * num;
        const umax budget = max_ns_u - whole_ns;
        const umax rem = raw % den;
        const umax rem_ns =
            (rem <= (std::numeric_limits<umax>::max() / num)) ? ((rem * num) / den) : max_ns_u;
        return (rem_ns >= budget) ? duration::max()
                                  : duration{static_cast<duration::rep>(whole_ns + rem_ns)};
#endif
    }
}

[[nodiscard]] inline time_point saturating_add_now(time_point now, duration delta) noexcept {
    if (delta <= duration::zero()) {
        return now;
    }
    if (delta == duration::max()) {
        return time_point::max();
    }
    const auto max_tp = time_point::max();
    if (now >= max_tp) {
        return max_tp;
    }
    const auto headroom = max_tp - now;
    if (delta >= headroom) {
        return max_tp;
    }
    return now + delta;
}

class in_flight_guard {
public:
    explicit inline in_flight_guard(std::shared_ptr<sim_manager_state> state) noexcept
        : state_(std::move(state)) {
        if (state_) {
            ++state_->in_flight;
        }
    }

    in_flight_guard(const in_flight_guard&) = delete;
    in_flight_guard& operator=(const in_flight_guard&) = delete;

    inline in_flight_guard(in_flight_guard&& other) noexcept
        : state_(std::exchange(other.state_, nullptr)) {}

    inline in_flight_guard& operator=(in_flight_guard&& other) noexcept {
        if (this != &other) {
            release();
            state_ = std::exchange(other.state_, nullptr);
        }
        return *this;
    }

    inline ~in_flight_guard() noexcept { release(); }

private:
    inline void release() noexcept {
        if (state_) {
            MTHREAD_REQUIRE(state_->in_flight > 0);
            --state_->in_flight;
            state_.reset();
        }
    }

    std::shared_ptr<sim_manager_state> state_;
};

class class_permit_guard {
public:
    inline class_permit_guard(std::shared_ptr<sim_class_state> cls) noexcept
        : cls_(std::move(cls)) {}

    class_permit_guard(const class_permit_guard&) = delete;
    class_permit_guard& operator=(const class_permit_guard&) = delete;

    inline class_permit_guard(class_permit_guard&& other) noexcept
        : cls_(std::exchange(other.cls_, nullptr)) {}

    inline class_permit_guard& operator=(class_permit_guard&& other) noexcept {
        if (this != &other) {
            release();
            cls_ = std::exchange(other.cls_, nullptr);
        }
        return *this;
    }

    inline ~class_permit_guard() noexcept { release(); }

private:
    inline void release() noexcept {
        if (cls_) {
            MTHREAD_REQUIRE(cls_->in_use > 0);
            --cls_->in_use;
            cls_.reset();
        }
    }

    std::shared_ptr<sim_class_state> cls_;
};

template <typename T> struct is_result : std::false_type {};
template <typename T> struct is_result<result<T>> : std::true_type {};

template <typename T> struct unwrap_result {
    using type = T;
};
template <typename T> struct unwrap_result<result<T>> {
    using type = T;
};

template <typename Fn, typename... Args>
concept sim_mgr_invocable = std::constructible_from<std::decay_t<Fn>, Fn> &&
                            (std::constructible_from<std::decay_t<Args>, Args> && ...) &&
                            (std::invocable<std::decay_t<Fn>, stop_token, std::decay_t<Args>...> ||
                             std::invocable<std::decay_t<Fn>, std::decay_t<Args>...>);

template <typename Fn, typename... Args>
concept sim_mgr_repeating_invocable =
    std::constructible_from<std::decay_t<Fn>, Fn> &&
    (std::constructible_from<std::decay_t<Args>, Args> && ...) &&
    (std::invocable<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...> ||
     std::invocable<std::decay_t<Fn>&, std::decay_t<Args>&...>);

template <typename Fn, typename... Args> struct invoke_meta {
    static constexpr bool takes_stop =
        std::invocable<std::decay_t<Fn>, stop_token, std::decay_t<Args>...>;
    using raw_invoke =
        std::conditional_t<takes_stop,
                           std::invoke_result<std::decay_t<Fn>, stop_token, std::decay_t<Args>...>,
                           std::invoke_result<std::decay_t<Fn>, std::decay_t<Args>...>>;
    using raw_type = typename raw_invoke::type;
    using safe_raw = std::conditional_t<std::is_reference_v<raw_type>, void, raw_type>;
    using value_type = std::remove_cv_t<typename unwrap_result<safe_raw>::type>;
};

template <typename Fn, typename... Args> struct repeating_meta {
    static constexpr bool takes_stop =
        std::invocable<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...>;
    using raw_invoke = std::conditional_t<
        takes_stop, std::invoke_result<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...>,
        std::invoke_result<std::decay_t<Fn>&, std::decay_t<Args>&...>>;
    using raw_type = typename raw_invoke::type;
};

template <typename Fn, typename... Args>
[[nodiscard]] auto make_tracked_wrapper(const std::shared_ptr<sim_manager_state>& state, Fn&& fn,
                                        Args&&... args) {
    in_flight_guard guard{state};
    auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
    auto bound_args = std::make_tuple(std::forward<Args>(args)...);
    return [g = std::move(guard), f = std::move(bound_fn), a = std::move(bound_args),
            state](const stop_token& tok) mutable {
        auto local_guard = std::move(g);
        if constexpr (std::invocable<std::decay_t<Fn>, stop_token, std::decay_t<Args>...>) {
            stop_source linked;
            linked.link(tok);
            linked.link(state->root_stop.token());
            return std::apply(
                [&](auto&&... xs) {
                    return std::invoke(f, linked.token(), std::forward<decltype(xs)>(xs)...);
                },
                std::move(a));
        } else {
            (void)tok;
            return std::apply(
                [&](auto&&... xs) { return std::invoke(f, std::forward<decltype(xs)>(xs)...); },
                std::move(a));
        }
    };
}

template <typename Fn, typename... Args>
[[nodiscard]] auto make_admitted_wrapper(const std::shared_ptr<sim_manager_state>& state,
                                         class_permit_guard permit, Fn&& fn, Args&&... args) {
    in_flight_guard guard{state};
    auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
    auto bound_args = std::make_tuple(std::forward<Args>(args)...);
    return [g = std::move(guard), p = std::move(permit), f = std::move(bound_fn),
            a = std::move(bound_args), state](const stop_token& tok) mutable {
        auto local_guard = std::move(g);
        auto local_permit = std::move(p);
        if constexpr (std::invocable<std::decay_t<Fn>, stop_token, std::decay_t<Args>...>) {
            stop_source linked;
            linked.link(tok);
            linked.link(state->root_stop.token());
            return std::apply(
                [&](auto&&... xs) {
                    return std::invoke(f, linked.token(), std::forward<decltype(xs)>(xs)...);
                },
                std::move(a));
        } else {
            (void)tok;
            return std::apply(
                [&](auto&&... xs) { return std::invoke(f, std::forward<decltype(xs)>(xs)...); },
                std::move(a));
        }
    };
}

template <typename Fn, typename... Args>
[[nodiscard]] auto make_repeating_wrapper(const std::shared_ptr<sim_manager_state>& state, Fn&& fn,
                                          Args&&... args) {
    using raw_ret = typename repeating_meta<Fn, Args...>::raw_type;
    static_assert(std::is_void_v<raw_ret> || std::same_as<raw_ret, result<void>>,
                  "sim_manager::run_every callable must return void or result<void>");
    auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
    auto bound_args = std::make_tuple(std::forward<Args>(args)...);
    return [state, f = std::move(bound_fn),
            a = std::move(bound_args)](const stop_token& tok) mutable -> result<void> {
        if (state->phase != sim_lifecycle_phase::open || state->root_stop.stop_requested() ||
            state->repeating_stop.stop_requested()) {
            return fail(errc::cancelled);
        }
        in_flight_guard tick_guard{state};
        if constexpr (std::invocable<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...>) {
            stop_source linked;
            linked.link(tok);
            linked.link(state->root_stop.token());
            linked.link(state->repeating_stop.token());
            if constexpr (std::is_void_v<raw_ret>) {
                std::apply([&](auto&... xs) { std::invoke(f, linked.token(), xs...); }, a);
                return ok();
            } else {
                return std::apply(
                    [&](auto&... xs) { return std::invoke(f, linked.token(), xs...); }, a);
            }
        } else {
            (void)tok;
            if constexpr (std::is_void_v<raw_ret>) {
                std::apply([&](auto&... xs) { std::invoke(f, xs...); }, a);
                return ok();
            } else {
                return std::apply([&](auto&... xs) { return std::invoke(f, xs...); }, a);
            }
        }
    };
}

} // namespace mthread::sim_manager_detail

export namespace mthread {

struct sim_manager_options {
    std::uint64_t seed{0};
    fault_policy faults{};
    bool trace_enabled{true};
    std::size_t max_trace_events{0};
};

class sim_task_class {
    friend class sim_manager;

    inline sim_task_class(std::shared_ptr<sim_manager_detail::sim_class_state> state,
                          std::uint64_t owner_id) noexcept
        : state_(std::move(state)), owner_id_(owner_id) {}

    std::shared_ptr<sim_manager_detail::sim_class_state> state_;
    std::uint64_t owner_id_{0};

public:
    inline sim_task_class() noexcept = default;
};

// Deterministic runtime policy layer mirroring mthread::manager over sim_scheduler.
// Built strictly from public modules; users can drive sim_scheduler directly for the same behavior.
class sim_manager {
    inline sim_manager(std::shared_ptr<sim_manager_detail::sim_manager_state> state,
                       sim_scheduler sched) noexcept
        : state_(std::move(state)), sched_(std::move(sched)) {
#if MTHREAD_ENABLE_CORO
        if (state_) {
            state_->sched_ref = sched_.state_;
        }
#endif
    }

#if MTHREAD_ENABLE_CORO
    [[nodiscard]] inline coro_scheduler make_coro_scheduler() const noexcept {
        auto sched_fn = [](void* ctx, priority prio, coro_scheduler::thunk_t fn,
                           void* arg) noexcept -> result<void> {
            auto* st = static_cast<sim_manager_detail::sim_manager_state*>(ctx);
            auto sched_st = st->sched_ref.lock();
            if (!sched_st) {
                return fail(errc::closed);
            }
            return sim_detail::enqueue_sim_coro_thunk(*sched_st, prio, sched_st->clk.now(), fn,
                                                      arg);
        };
        auto sched_at_fn = [](void* ctx, time_point when, priority prio, coro_scheduler::thunk_t fn,
                              void* arg) noexcept -> result<void> {
            auto* st = static_cast<sim_manager_detail::sim_manager_state*>(ctx);
            auto sched_st = st->sched_ref.lock();
            if (!sched_st) {
                return fail(errc::closed);
            }
            return sim_detail::enqueue_sim_coro_thunk(*sched_st, prio, when, fn, arg);
        };
        auto in_fn = [](void* ctx) noexcept -> bool {
            auto* st = static_cast<sim_manager_detail::sim_manager_state*>(ctx);
            auto sched_st = st->sched_ref.lock();
            return sched_st && sched_st->current_task_id != 0;
        };
        return coro_scheduler{
            .ctx = state_.get(),
            .schedule = sched_fn,
            .schedule_at = sched_at_fn,
            .in_scheduler = in_fn,
        };
    }

    template <typename T> struct sim_coro_driver {
        std::shared_ptr<sim_manager_detail::sim_manager_state> mgr_state;
        std::shared_ptr<sim_detail::sim_task_shared<T>> task_sh;
        stop_source merged_stop{};
        typename co_task<T>::handle_type handle{nullptr};

        static inline void
        finish_counters(const std::shared_ptr<sim_manager_detail::sim_manager_state>& st) noexcept {
            if (st) {
                MTHREAD_REQUIRE(st->coro_runs > 0);
                MTHREAD_REQUIRE(st->in_flight > 0);
                --st->coro_runs;
                --st->in_flight;
            }
        }

        static inline void on_complete(void* raw) noexcept {
            auto* self = static_cast<sim_coro_driver*>(raw);
            auto mst = std::move(self->mgr_state);
            auto tsh = std::move(self->task_sh);
            auto h = std::exchange(self->handle, nullptr);
            result<T> res = fail(errc::cancelled);
            if (h) {
                res = std::move(h.promise().outcome);
                h.destroy();
            }
            delete self;
            if (tsh) {
                if (!res) {
                    tsh->finish_error(res.error());
                } else if constexpr (std::is_void_v<T>) {
                    tsh->finish_void();
                } else {
                    tsh->value.emplace(std::move(*res));
                    tsh->finish_void();
                }
            }
            finish_counters(mst);
        }

        static inline void start_thunk(void* raw, bool dropped) noexcept {
            auto* self = static_cast<sim_coro_driver*>(raw);
            if (dropped || !self->task_sh || self->task_sh->cancel_requested ||
                self->task_sh->stop_src.stop_requested()) {
                auto mst = std::move(self->mgr_state);
                auto tsh = std::move(self->task_sh);
                auto h = std::exchange(self->handle, nullptr);
                if (h) {
                    h.destroy();
                }
                delete self;
                if (tsh) {
                    tsh->finish_cancelled();
                }
                finish_counters(mst);
                return;
            }
            self->task_sh->state = task_state::running;
            self->handle.resume();
        }
    };

    [[nodiscard]] inline bool any_live_coro_work() const noexcept {
        if (state_->coro_runs > 0) {
            return true;
        }
        return std::ranges::any_of(state_->scopes.scopes,
                                   [](const async_scope_ref& sc) { return !sc.is_idle(); });
    }

    [[nodiscard]] inline result<void>
    pump_coro_work(std::span<const async_scope_ref> live_scopes) noexcept {
        auto is_done = [&]() noexcept {
            if (state_->coro_runs > 0) {
                return false;
            }
            return std::ranges::all_of(live_scopes,
                                       [](const async_scope_ref& sc) { return sc.is_idle(); });
        };
#if !MTHREAD_NO_EXCEPTIONS
        try {
            while (!is_done()) {
                if (sched_.step_now()) {
                    continue;
                }
                const auto next = sched_.next_timer_at();
                if (!next.has_value()) {
                    return fail(errc::misuse);
                }
                sched_.clock().advance_to(*next);
            }
            return ok();
        } catch (...) {
            return fail(errc::resource_exhausted);
        }
#else
        while (!is_done()) {
            if (sched_.step_now()) {
                continue;
            }
            const auto next = sched_.next_timer_at();
            if (!next.has_value()) {
                return fail(errc::misuse);
            }
            sched_.clock().advance_to(*next);
        }
        return ok();
#endif
    }
#endif

    [[nodiscard]] inline result<sim_manager_detail::class_permit_guard>
    acquire_permit(const sim_task_class& cls, duration timeout, bool try_only,
                   const stop_token& tok) {
        if (!cls.state_ || cls.owner_id_ != state_->owner_id) {
            return fail(errc::misuse);
        }
        if (!try_only && sched_.in_task()) {
            return fail(errc::misuse);
        }
        if (!try_only && (tok.requested() || state_->root_stop.stop_requested())) {
            return fail(errc::cancelled);
        }
        if (state_->phase != sim_manager_detail::sim_lifecycle_phase::open ||
            state_->close_stop.stop_requested()) {
            return fail(errc::closed);
        }
        const time_point limit =
            sim_manager_detail::saturating_add_now(sched_.clock().now(), timeout);
        while (cls.state_->in_use >= cls.state_->max_concurrent) {
            if (try_only) {
                return fail(errc::would_block);
            }
            if (tok.requested() || state_->root_stop.stop_requested()) {
                return fail(errc::cancelled);
            }
            if (state_->phase != sim_manager_detail::sim_lifecycle_phase::open ||
                state_->close_stop.stop_requested()) {
                return fail(errc::closed);
            }
            if (sched_.step_now()) {
                continue;
            }
            const auto next = sched_.next_timer_at();
            if (!next.has_value()) {
                if (limit != time_point::max()) {
                    sched_.clock().advance_to(limit);
                    return fail(errc::timed_out);
                }
                return fail(errc::misuse);
            }
            if (*next > limit) {
                sched_.clock().advance_to(limit);
                return fail(errc::timed_out);
            }
            sched_.clock().advance_to(*next);
        }
        if (!try_only && (tok.requested() || state_->root_stop.stop_requested())) {
            return fail(errc::cancelled);
        }
        if (state_->phase != sim_manager_detail::sim_lifecycle_phase::open ||
            state_->close_stop.stop_requested()) {
            return fail(errc::closed);
        }
        ++cls.state_->in_use;
        return ok(sim_manager_detail::class_permit_guard{cls.state_});
    }

    template <typename Fn, typename... Args>
    [[nodiscard]] auto admit_and_run(const sim_task_class& cls, duration timeout, bool try_only,
                                     const stop_token& tok, Fn&& fn, Args&&... args)
        -> result<sim_task<typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type>> {
        static_assert(
            !std::is_reference_v<typename sim_manager_detail::invoke_meta<Fn, Args...>::raw_type>,
            "sim_manager::run callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(state_ != nullptr);
        auto permit = acquire_permit(cls, timeout, try_only, tok);
        if (!permit) {
            return fail(permit.error());
        }
        auto wrapped = sim_manager_detail::make_admitted_wrapper(
            state_, std::move(*permit), std::forward<Fn>(fn), std::forward<Args>(args)...);
        return ok(sched_.run(priority::normal, std::move(wrapped)));
    }

    [[nodiscard]] static inline std::uint64_t next_owner_id() noexcept {
        return sim_detail::next_sim_manager_owner_id();
    }

public:
    explicit inline sim_manager(std::uint64_t seed)
        : sim_manager(sim_manager_options{.seed = seed}) {}

    explicit inline sim_manager(sim_manager_options opts)
        : sim_manager(std::make_shared<sim_manager_detail::sim_manager_state>(next_owner_id()),
                      sim_scheduler{opts.seed, sim_scheduler_options{
                                                   .faults = opts.faults,
                                                   .trace_enabled = opts.trace_enabled,
                                                   .max_trace_events = opts.max_trace_events,
                                               }}) {}

    explicit inline sim_manager(sim_scheduler&& adopted)
        : sim_manager(std::make_shared<sim_manager_detail::sim_manager_state>(next_owner_id()),
                      std::move(adopted)) {}

    inline ~sim_manager() noexcept {
        if (state_) {
            (void)stop();
        }
    }

    sim_manager(const sim_manager&) = delete;
    sim_manager& operator=(const sim_manager&) = delete;

    inline sim_manager(sim_manager&&) noexcept = default;

    inline sim_manager& operator=(sim_manager&& other) noexcept {
        if (this != &other) {
            if (state_) {
                (void)stop();
            }
            state_ = std::move(other.state_);
            sched_ = std::move(other.sched_);
        }
        return *this;
    }

    [[nodiscard]] static inline result<sim_manager> create(sim_manager_options opts = {}) {
        auto sched_res =
            sim_scheduler::create(opts.seed, sim_scheduler_options{
                                                 .faults = opts.faults,
                                                 .trace_enabled = opts.trace_enabled,
                                                 .max_trace_events = opts.max_trace_events,
                                             });
        if (!sched_res) {
            return fail(sched_res.error());
        }
        auto state = std::make_shared<sim_manager_detail::sim_manager_state>(next_owner_id());
        return ok(sim_manager{std::move(state), std::move(*sched_res)});
    }

    [[nodiscard]] static inline result<sim_manager> create(sim_scheduler&& adopted) {
        auto state = std::make_shared<sim_manager_detail::sim_manager_state>(next_owner_id());
        return ok(sim_manager{std::move(state), std::move(adopted)});
    }

    // Escape hatches: underlying public objects users can drive directly.
    [[nodiscard]] inline sim_scheduler& scheduler() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return sched_;
    }

    [[nodiscard]] inline const sim_scheduler& scheduler() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return sched_;
    }

    [[nodiscard]] inline sim_clock& clock() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return sched_.clock();
    }

    [[nodiscard]] inline const sim_clock& clock() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return sched_.clock();
    }

    [[nodiscard]] inline stop_token token() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->root_stop.token();
    }

    // Deterministic stepping forwarders.
    [[nodiscard]] inline bool step() {
        MTHREAD_REQUIRE(state_ != nullptr);
        return sched_.step();
    }

    [[nodiscard]] inline result<void> run_until_idle() {
        MTHREAD_REQUIRE(state_ != nullptr);
        return sched_.run_until_idle();
    }

    [[nodiscard]] inline result<void> run_for(duration delta) {
        MTHREAD_REQUIRE(state_ != nullptr);
        return sched_.run_for(delta);
    }

    [[nodiscard]] inline result<void> run_until(time_point target) {
        MTHREAD_REQUIRE(state_ != nullptr);
        return sched_.run_until(target);
    }

    // Per-class deterministic admission control.
    [[nodiscard]] inline result<sim_task_class> add_class(std::size_t max_concurrent) {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (max_concurrent == 0) {
            return fail(errc::invalid_argument);
        }
        auto cls_state = std::make_shared<sim_manager_detail::sim_class_state>();
        cls_state->max_concurrent = max_concurrent;
        return ok(sim_task_class{std::move(cls_state), state_->owner_id});
    }

    // Tracked submission mirroring mthread::manager.
    template <typename Fn, typename... Args>
        requires(!std::same_as<std::remove_cvref_t<Fn>, priority>) &&
                (!std::same_as<std::remove_cvref_t<Fn>, sim_task_class>) &&
                sim_manager_detail::sim_mgr_invocable<Fn, Args...> &&
                (std::is_void_v<
                     typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                 std::move_constructible<
                     typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run(Fn&& fn, Args&&... args) {
        return run(priority::normal, std::forward<Fn>(fn), std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires sim_manager_detail::sim_mgr_invocable<Fn, Args...> &&
                 (std::is_void_v<
                      typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run(priority prio, Fn&& fn, Args&&... args)
        -> sim_task<typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type> {
        static_assert(
            !std::is_reference_v<typename sim_manager_detail::invoke_meta<Fn, Args...>::raw_type>,
            "sim_manager::run callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(state_ != nullptr);
        using R = typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type;
        if (state_->phase != sim_manager_detail::sim_lifecycle_phase::open) {
            return sim_task<R>::failed(errc::closed);
        }
        auto wrapped = sim_manager_detail::make_tracked_wrapper(state_, std::forward<Fn>(fn),
                                                                std::forward<Args>(args)...);
        return sched_.run(prio, std::move(wrapped));
    }

    template <typename Fn, typename... Args>
        requires(!std::same_as<std::remove_cvref_t<Fn>, stop_token>) &&
                sim_manager_detail::sim_mgr_invocable<Fn, Args...> &&
                (std::is_void_v<
                     typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                 std::move_constructible<
                     typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run(const sim_task_class& cls, Fn&& fn, Args&&... args) {
        return admit_and_run(cls, duration::max(), false, {}, std::forward<Fn>(fn),
                             std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires sim_manager_detail::sim_mgr_invocable<Fn, Args...> &&
                 (std::is_void_v<
                      typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run(const sim_task_class& cls, const stop_token& tok, Fn&& fn,
                           Args&&... args) {
        return admit_and_run(cls, duration::max(), false, tok, std::forward<Fn>(fn),
                             std::forward<Args>(args)...);
    }

    template <typename Rep, typename Period, typename Fn, typename... Args>
        requires(!std::same_as<std::remove_cvref_t<Fn>, stop_token>) &&
                sim_manager_detail::sim_mgr_invocable<Fn, Args...> &&
                (std::is_void_v<
                     typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                 std::move_constructible<
                     typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run_in(std::chrono::duration<Rep, Period> timeout, const sim_task_class& cls,
                              Fn&& fn, Args&&... args) {
        const duration dur = sim_manager_detail::saturating_to_duration(timeout);
        return admit_and_run(cls, dur, false, {}, std::forward<Fn>(fn),
                             std::forward<Args>(args)...);
    }

    template <typename Rep, typename Period, typename Fn, typename... Args>
        requires sim_manager_detail::sim_mgr_invocable<Fn, Args...> &&
                 (std::is_void_v<
                      typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run_in(std::chrono::duration<Rep, Period> timeout, const sim_task_class& cls,
                              const stop_token& tok, Fn&& fn, Args&&... args) {
        const duration dur = sim_manager_detail::saturating_to_duration(timeout);
        return admit_and_run(cls, dur, false, tok, std::forward<Fn>(fn),
                             std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires sim_manager_detail::sim_mgr_invocable<Fn, Args...> &&
                 (std::is_void_v<
                      typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto try_run(const sim_task_class& cls, Fn&& fn, Args&&... args) {
        return admit_and_run(cls, duration::zero(), true, {}, std::forward<Fn>(fn),
                             std::forward<Args>(args)...);
    }

    template <typename Rep, typename Period, typename Fn, typename... Args>
        requires sim_manager_detail::sim_mgr_invocable<Fn, Args...> &&
                 (std::is_void_v<
                      typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run_after(std::chrono::duration<Rep, Period> delay, Fn&& fn,
                                 Args&&... args) {
        static_assert(
            !std::is_reference_v<typename sim_manager_detail::invoke_meta<Fn, Args...>::raw_type>,
            "sim_manager::run_after callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(state_ != nullptr);
        using R = typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type;
        if (state_->phase != sim_manager_detail::sim_lifecycle_phase::open) {
            return sim_task<R>::failed(errc::closed);
        }
        auto wrapped = sim_manager_detail::make_tracked_wrapper(state_, std::forward<Fn>(fn),
                                                                std::forward<Args>(args)...);
        return sched_.run_after(delay, std::move(wrapped));
    }

    template <typename Fn, typename... Args>
        requires sim_manager_detail::sim_mgr_invocable<Fn, Args...> &&
                 (std::is_void_v<
                      typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run_at(time_point when, Fn&& fn, Args&&... args)
        -> sim_task<typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type> {
        static_assert(
            !std::is_reference_v<typename sim_manager_detail::invoke_meta<Fn, Args...>::raw_type>,
            "sim_manager::run_at callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(state_ != nullptr);
        using R = typename sim_manager_detail::invoke_meta<Fn, Args...>::value_type;
        if (state_->phase != sim_manager_detail::sim_lifecycle_phase::open) {
            return sim_task<R>::failed(errc::closed);
        }
        auto wrapped = sim_manager_detail::make_tracked_wrapper(state_, std::forward<Fn>(fn),
                                                                std::forward<Args>(args)...);
        return sched_.run_at(when, std::move(wrapped));
    }

    template <typename Rep, typename Period, typename Fn, typename... Args>
        requires sim_manager_detail::sim_mgr_repeating_invocable<Fn, Args...>
    [[nodiscard]] sim_task<void> run_every(std::chrono::duration<Rep, Period> interval, Fn&& fn,
                                           Args&&... args) {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (state_->phase != sim_manager_detail::sim_lifecycle_phase::open) {
            return sim_task<void>::failed(errc::closed);
        }
        auto wrapped = sim_manager_detail::make_repeating_wrapper(state_, std::forward<Fn>(fn),
                                                                  std::forward<Args>(args)...);
        return sched_.run_every(interval, std::move(wrapped));
    }

    template <typename Fn, typename... Args>
        requires sim_manager_detail::sim_mgr_invocable<Fn, Args...>
    [[nodiscard]] result<void> post(Fn&& fn, Args&&... args) {
        static_assert(
            std::is_void_v<typename sim_manager_detail::invoke_meta<Fn, Args...>::raw_type>,
            "sim_manager::post requires a callable returning void");
        MTHREAD_REQUIRE(state_ != nullptr);
        if (state_->phase != sim_manager_detail::sim_lifecycle_phase::open) {
            return fail(errc::closed);
        }
        auto wrapped = sim_manager_detail::make_tracked_wrapper(state_, std::forward<Fn>(fn),
                                                                std::forward<Args>(args)...);
        return sched_.post(std::move(wrapped));
    }

    [[nodiscard]] inline std::size_t in_flight() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->in_flight;
    }

    [[nodiscard]] inline result<void> wait_idle(const stop_token& tok = {}) {
        return wait_idle_in(duration::max(), tok);
    }

    [[nodiscard]] inline result<void> wait_idle_in(duration timeout, const stop_token& tok = {}) {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (sched_.in_task()) {
            return fail(errc::misuse);
        }
        const time_point limit =
            sim_manager_detail::saturating_add_now(sched_.clock().now(), timeout);
        // Decision #16: wait_idle_in tracks only sim_manager submissions, not escape-hatch work.
        while (state_->in_flight > 0) {
            if (tok.requested()) {
                return fail(errc::cancelled);
            }
            if (sched_.step_now()) {
                continue;
            }
            const auto next = sched_.next_timer_at();
            if (!next.has_value()) {
                if (timeout == duration::max()) {
                    return fail(errc::misuse);
                }
                sched_.clock().advance_to(limit);
                return fail(errc::timed_out);
            }
            if (*next > limit) {
                sched_.clock().advance_to(limit);
                return fail(errc::timed_out);
            }
            sched_.clock().advance_to(*next);
        }
        return ok();
    }

    // Lifecycle mirroring mthread::manager (Decisions #13 and #19).
    [[nodiscard]] inline result<void> stop() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        // Request root_stop before setting stopping / close_stop so concurrent admission
        // reports errc::cancelled rather than errc::closed (matching mthread::manager::stop()).
        (void)state_->root_stop.request_stop();
        (void)state_->repeating_stop.request_stop();
        if (state_->phase != sim_manager_detail::sim_lifecycle_phase::closed) {
            state_->phase = sim_manager_detail::sim_lifecycle_phase::stopping;
        }
        (void)state_->close_stop.request_stop();
#if MTHREAD_ENABLE_CORO
        const auto live_scopes = state_->scopes.close_and_view();
        for (const auto& sc : live_scopes) {
            sc.cancel_all();
        }
        if (sched_.in_task()) {
            if (any_live_coro_work()) {
                // Defer sched_.stop() while live coroutine work needs the scheduler to unwind.
                return ok();
            }
            return sched_.stop();
        }
        // Join-Before-Stop: drain cancelled scopes and direct coro_runs before sched_.stop().
        const auto drain_res = pump_coro_work(live_scopes);
#endif
        state_->phase = sim_manager_detail::sim_lifecycle_phase::closed;
        auto stop_res = sched_.stop();
#if MTHREAD_ENABLE_CORO
        if (stop_res && !drain_res) {
            return drain_res;
        }
#endif
        return stop_res;
    }

    [[nodiscard]] inline result<void> close() {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (sched_.in_task()) {
            return fail(errc::misuse);
        }
        if (state_->phase == sim_manager_detail::sim_lifecycle_phase::closed) {
            return ok();
        }
        if (state_->phase == sim_manager_detail::sim_lifecycle_phase::stopping) {
            return stop();
        }
        state_->phase = sim_manager_detail::sim_lifecycle_phase::closing;
        (void)state_->repeating_stop.request_stop();
        (void)state_->close_stop.request_stop();
#if MTHREAD_ENABLE_CORO
        const auto live_scopes = state_->scopes.close_and_view();
        for (const auto& sc : live_scopes) {
            sc.close();
        }
        const auto drain_res = pump_coro_work(live_scopes);
#endif
        auto res = sched_.close();
        state_->phase = sim_manager_detail::sim_lifecycle_phase::closed;
#if MTHREAD_ENABLE_CORO
        if (res && !drain_res) {
            return drain_res;
        }
#endif
        return res;
    }

    [[nodiscard]] inline result<void> shutdown_in(duration timeout) {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (sched_.in_task()) {
            return fail(errc::misuse);
        }
        if (state_->phase == sim_manager_detail::sim_lifecycle_phase::closed) {
            return ok();
        }
        if (state_->phase == sim_manager_detail::sim_lifecycle_phase::stopping) {
            return stop();
        }
        state_->phase = sim_manager_detail::sim_lifecycle_phase::closing;
        (void)state_->repeating_stop.request_stop();
        (void)state_->close_stop.request_stop();
#if MTHREAD_ENABLE_CORO
        const auto live_scopes = state_->scopes.close_and_view();
        for (const auto& sc : live_scopes) {
            sc.close();
        }
#endif
        const time_point limit =
            sim_manager_detail::saturating_add_now(sched_.clock().now(), timeout);
        auto all_drained = [&]() noexcept {
            if (state_->in_flight > 0) {
                return false;
            }
#if MTHREAD_ENABLE_CORO
            if (state_->coro_runs > 0) {
                return false;
            }
            for (const auto& sc : live_scopes) {
                if (!sc.is_idle()) {
                    return false;
                }
            }
#endif
            return true;
        };
        // Decision #16: drain tracked in_flight (and live scopes/coro_runs) before closing;
        // sched_.close() drains escape-hatch work afterward.
        while (!all_drained()) {
            if (sched_.step_now()) {
                continue;
            }
            const auto next = sched_.next_timer_at();
            if (!next.has_value()) {
                (void)stop();
                return fail(timeout == duration::max() ? errc::misuse : errc::timed_out);
            }
            if (*next > limit) {
                sched_.clock().advance_to(limit);
                (void)stop();
                return fail(errc::timed_out);
            }
            sched_.clock().advance_to(*next);
        }
        auto close_res = sched_.close();
        state_->phase = sim_manager_detail::sim_lifecycle_phase::closed;
        return close_res;
    }

#if MTHREAD_ENABLE_CORO
    template <typename T> [[nodiscard]] sim_task<T> run(co_task<T> task) {
        return run(priority::normal, std::move(task));
    }

    template <typename T> [[nodiscard]] sim_task<T> run(priority prio, co_task<T> task) {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (task.allocation_failed()) {
            return sim_task<T>::failed(errc::resource_exhausted);
        }
        MTHREAD_REQUIRE(task.valid());
        if (state_->phase != sim_manager_detail::sim_lifecycle_phase::open) {
            return sim_task<T>::failed(errc::closed);
        }

        auto task_sh = std::make_shared<sim_detail::sim_task_shared<T>>();
        task_sh->id = sched_.state_->next_task_id++;
        ++state_->in_flight;
        ++state_->coro_runs;

        auto* driver = new (std::nothrow) sim_coro_driver<T>{
            .mgr_state = state_,
            .task_sh = task_sh,
            .handle = task.release_handle(),
        };
        if (driver == nullptr) {
            --state_->coro_runs;
            --state_->in_flight;
            return sim_task<T>::failed(errc::resource_exhausted);
        }
        driver->merged_stop.link(task_sh->stop_src.token());
        driver->merged_stop.link(state_->root_stop.token());

        auto sched = make_coro_scheduler();
        auto& p = driver->handle.promise();
        p.ctx.tok = driver->merged_stop.token();
        p.ctx.sched = sched;
        p.ctx.prio = prio;
        p.on_complete = &sim_coro_driver<T>::on_complete;
        p.on_complete_arg = driver;

        auto res = sched.post(prio, &sim_coro_driver<T>::start_thunk, driver);
        if (!res) {
            auto h = std::exchange(driver->handle, nullptr);
            delete driver;
            if (h) {
                h.destroy();
            }
            --state_->coro_runs;
            --state_->in_flight;
            task_sh->finish_error(res.error());
        }
        return sim_task<T>{std::move(task_sh), sched_.state_};
    }

    [[nodiscard]] inline ::mthread::strand strand() {
        MTHREAD_REQUIRE(state_ != nullptr);
        return ::mthread::strand{make_coro_scheduler()};
    }

    [[nodiscard]] inline ::mthread::async_scope async_scope() {
        MTHREAD_REQUIRE(state_ != nullptr);
        ::mthread::async_scope sc{make_coro_scheduler(), state_->root_stop.token()};
        if (!state_->scopes.try_add_and_maybe_prune(sc.ref())) {
            sc.close();
        }
        return sc;
    }
#endif

private:
    std::shared_ptr<sim_manager_detail::sim_manager_state> state_;
    sim_scheduler sched_;
};

} // namespace mthread
