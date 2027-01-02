module;
#include <mthread/macros.hpp>

export module mthread.sim:scheduler;

import std;
import mthread.core;
import mthread.time;
import mthread.fn;
import mthread.exec;
import :clock;
import :faults;

export namespace mthread {

enum class sim_trace_kind : std::uint8_t {
    scheduled,
    started,
    completed,
    cancelled,
    failed,
    fault_dropped,
    fault_injected,
    clock_advanced,
    shutdown_close,
    shutdown_stop,
    shutdown_timeout,
};

struct sim_trace_event {
    std::uint64_t seq{0};
    time_point when{};
    std::uint64_t task_id{0};
    sim_trace_kind kind{sim_trace_kind::scheduled};
    error err{};

    friend constexpr bool operator==(const sim_trace_event&,
                                     const sim_trace_event&) noexcept = default;
};

struct sim_scheduler_options {
    fault_policy faults{};
    bool trace_enabled{true};
    std::size_t max_trace_events{0}; // 0 = unlimited
};

template <typename T> class sim_task;
class sim_scheduler;

} // namespace mthread

namespace mthread::sim_detail {

// Monotonic owner ID used by sim_manager to reject cross-manager sim_task_class tokens.
[[nodiscard]] MTHREAD_SIM_API std::uint64_t next_sim_manager_owner_id() noexcept;

inline constexpr std::uint32_t rotl32(std::uint32_t x, int k) noexcept {
    return (x << k) | (x >> (32 - k));
}

inline constexpr std::uint64_t splitmix64(std::uint64_t& state) noexcept {
    state += 0x9e3779b97f4a7c15ULL;
    std::uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

// Per-scheduler xoshiro128++ PRNG; zero global state, identical sequences across OS/arch.
class sim_rng {
public:
    explicit constexpr inline sim_rng(std::uint64_t seed) noexcept {
        std::uint64_t sm = seed;
        const std::uint64_t a = splitmix64(sm);
        const std::uint64_t b = splitmix64(sm);
        s_[0] = static_cast<std::uint32_t>(a);
        s_[1] = static_cast<std::uint32_t>(a >> 32);
        s_[2] = static_cast<std::uint32_t>(b);
        s_[3] = static_cast<std::uint32_t>(b >> 32);
        if ((s_[0] | s_[1] | s_[2] | s_[3]) == 0U) {
            s_[0] = 0x6d2b79f5U;
        }
    }

    [[nodiscard]] constexpr inline std::uint32_t next_u32() noexcept {
        const std::uint32_t res = rotl32(s_[0] + s_[3], 7) + s_[0];
        const std::uint32_t t = s_[1] << 9;
        s_[2] ^= s_[0];
        s_[3] ^= s_[1];
        s_[1] ^= s_[2];
        s_[0] ^= s_[3];
        s_[2] ^= t;
        s_[3] = rotl32(s_[3], 11);
        return res;
    }

    [[nodiscard]] constexpr inline std::size_t next_index(std::size_t bound) noexcept {
        if (bound <= 1) {
            return 0;
        }
        return static_cast<std::size_t>(
            (static_cast<std::uint64_t>(next_u32()) * static_cast<std::uint64_t>(bound)) >> 32);
    }

    [[nodiscard]] constexpr inline std::uint64_t next_u64() noexcept {
        return (static_cast<std::uint64_t>(next_u32()) << 32) |
               static_cast<std::uint64_t>(next_u32());
    }

    [[nodiscard]] inline duration next_duration(duration lo, duration hi) noexcept {
        if (hi <= lo) {
            return lo;
        }
        const auto lo_rep = static_cast<std::uint64_t>(lo.count());
        const auto hi_rep = static_cast<std::uint64_t>(hi.count());
        const std::uint64_t span = hi_rep - lo_rep;
        if (span == std::numeric_limits<std::uint64_t>::max()) {
            return duration{static_cast<duration::rep>(next_u64())};
        }
        const std::uint64_t mod = span + 1U;
        // Rejection sampling eliminates modulo bias while preserving deterministic replay.
        const std::uint64_t threshold = (0ULL - mod) % mod;
        std::uint64_t r = 0;
        do {
            r = next_u64();
        } while (r < threshold);
        return duration{static_cast<duration::rep>(lo_rep + (r % mod))};
    }

private:
    std::array<std::uint32_t, 4> s_{};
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
concept sim_invocable = std::constructible_from<std::decay_t<Fn>, Fn> &&
                        (std::constructible_from<std::decay_t<Args>, Args> && ...) &&
                        (std::invocable<std::decay_t<Fn>, stop_token, std::decay_t<Args>...> ||
                         std::invocable<std::decay_t<Fn>, std::decay_t<Args>...>);

template <typename Fn, typename... Args>
concept sim_repeating_invocable =
    std::constructible_from<std::decay_t<Fn>, Fn> &&
    (std::constructible_from<std::decay_t<Args>, Args> && ...) &&
    (std::invocable<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...> ||
     std::invocable<std::decay_t<Fn>&, std::decay_t<Args>&...>);

template <typename Fn, typename... Args> struct lazy_sim_return {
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

template <typename Fn, typename... Args> struct lazy_sim_repeating_return {
    static constexpr bool takes_stop =
        std::invocable<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...>;
    using raw_invoke = std::conditional_t<
        takes_stop, std::invoke_result<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...>,
        std::invoke_result<std::decay_t<Fn>&, std::decay_t<Args>&...>>;
    using raw_type = typename raw_invoke::type;
};

// Non-polymorphic base keeps sim_task free of virtual tables and RTTI across -fno-rtti boundaries.
struct sim_task_shared_base {
    task_state state{task_state::pending};
    stop_source stop_src{};
    std::uint64_t id{0};
    bool is_repeating{false};
    bool value_consumed{false};
    bool cancel_requested{false};
    bool drop_armed{true};
    error err{};

    inline void request_cancel() noexcept {
        cancel_requested = true;
        (void)stop_src.request_stop();
    }

    inline void finish_cancelled() noexcept {
        if (!is_final(state)) {
            state = task_state::cancelled;
            err = error{errc::cancelled};
        }
    }

    inline void finish_void() noexcept {
        if (!is_final(state)) {
            state = task_state::completed;
        }
    }

    inline void finish_error(error e) noexcept {
        if (!is_final(state)) {
            state = (e == errc::cancelled) ? task_state::cancelled : task_state::failed;
            err = e;
        }
    }
};

template <typename T> struct sim_task_shared final : sim_task_shared_base {
    std::optional<T> value{};
};

template <> struct sim_task_shared<void> final : sim_task_shared_base {};

// NOLINTBEGIN(bugprone-exception-escape) -- body is enclosed in try/catch when exceptions enabled
template <typename T, typename Fn, typename... Args>
void execute_sim_task(const std::shared_ptr<sim_task_shared<T>>& shared, Fn& fn,
                      std::tuple<Args...>& args) noexcept {
    auto invoke_local = [&](auto& local_fn, auto& local_args) {
        if constexpr (std::invocable<std::decay_t<Fn>, stop_token, std::decay_t<Args>...>) {
            return std::apply(
                [&](auto&&... a) {
                    return std::invoke(local_fn, shared->stop_src.token(),
                                       std::forward<decltype(a)>(a)...);
                },
                std::move(local_args));
        } else {
            return std::apply(
                [&](auto&&... a) { return std::invoke(local_fn, std::forward<decltype(a)>(a)...); },
                std::move(local_args));
        }
    };

    auto store_result = [&](auto&& out) {
        using out_t = std::remove_cvref_t<decltype(out)>;
        if constexpr (is_result<out_t>::value) {
            if (!out) {
                shared->finish_error(out.error());
            } else if constexpr (std::is_void_v<T>) {
                shared->finish_void();
            } else {
                shared->value.emplace(std::move(*out));
                shared->finish_void();
            }
        } else if constexpr (std::is_void_v<T>) {
            shared->finish_void();
        } else {
            shared->value.emplace(std::forward<decltype(out)>(out));
            shared->finish_void();
        }
    };

#if !MTHREAD_NO_EXCEPTIONS
    try {
#endif
        if constexpr (std::is_void_v<typename lazy_sim_return<Fn, Args...>::raw_type>) {
            invoke_local(fn, args);
            shared->finish_void();
        } else {
            store_result(invoke_local(fn, args));
        }
#if !MTHREAD_NO_EXCEPTIONS
    } catch (...) {
        shared->finish_error(error_from_current_exception());
    }
#endif
}

template <typename Fn, typename... Args>
bool execute_sim_repeating_tick(const std::shared_ptr<sim_task_shared<void>>& shared, Fn& fn,
                                std::tuple<Args...>& args) noexcept {
    auto invoke_local = [&]() {
        if constexpr (std::invocable<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...>) {
            return std::apply(
                [&](auto&... a) { return std::invoke(fn, shared->stop_src.token(), a...); }, args);
        } else {
            return std::apply([&](auto&... a) { return std::invoke(fn, a...); }, args);
        }
    };

#if !MTHREAD_NO_EXCEPTIONS
    try {
#endif
        if constexpr (std::is_void_v<typename lazy_sim_repeating_return<Fn, Args...>::raw_type>) {
            invoke_local();
        } else {
            auto r = invoke_local();
            if (!r) {
                shared->finish_error(r.error());
                return false;
            }
        }
#if !MTHREAD_NO_EXCEPTIONS
    } catch (...) {
        shared->finish_error(error_from_current_exception());
        return false;
    }
#endif
    return !shared->cancel_requested && !shared->stop_src.stop_requested();
}
// NOLINTEND(bugprone-exception-escape)

enum class sim_phase : std::uint8_t {
    open,
    closing,
    closed,
};

struct sim_entry {
    std::uint64_t seq{0};
    time_point due_at{};
    priority prio{priority::normal};
    duration interval{duration::zero()};
    bool is_repeating{false};
    std::uint64_t task_id{0};
    bool is_internal_thunk{false};
    std::shared_ptr<sim_task_shared_base> task{};
    fn::unique_fn<bool() noexcept> run_once{};
};

struct timer_min_heap_cmp {
    [[nodiscard]] constexpr bool operator()(const sim_entry& a, const sim_entry& b) const noexcept {
        if (a.due_at != b.due_at) {
            return a.due_at > b.due_at;
        }
        return a.seq > b.seq;
    }
};

struct sim_scheduler_state {
    explicit inline sim_scheduler_state(std::uint64_t seed_val, sim_scheduler_options opts) noexcept
        : seed(seed_val), rng(seed_val), faults(opts.faults), trace_enabled(opts.trace_enabled),
          max_trace_events(opts.max_trace_events) {}

    std::uint64_t seed{0};
    sim_rng rng;
    sim_clock clk{};
    fault_policy faults{};
    bool trace_enabled{true};
    std::size_t max_trace_events{0};
    std::uint64_t next_entry_seq{1};
    std::uint64_t next_trace_seq{1};
    std::uint64_t next_task_id{1};
    std::uint64_t current_task_id{0};
    std::size_t pending_non_repeating{0};
    std::size_t repeating{0};
    std::array<bool, 3> bucket_dirty{};
    sim_phase phase{sim_phase::open};
    std::array<std::vector<sim_entry>, 3> ready{};
    std::vector<sim_entry> timers{};
    std::vector<sim_trace_event> trace{};

    inline void note_added(const sim_entry& e) noexcept {
        if (e.is_repeating) {
            ++repeating;
        } else {
            ++pending_non_repeating;
        }
    }

    inline void note_removed(const sim_entry& e) noexcept {
        if (e.is_repeating) {
            if (repeating > 0) {
                --repeating;
            }
        } else if (pending_non_repeating > 0) {
            --pending_non_repeating;
        }
    }

    inline void push_ready(sim_entry&& e) {
        const auto idx = static_cast<std::size_t>(e.prio);
        auto& bucket = ready[idx];
        if (!bucket.empty() && bucket.back().seq > e.seq) {
            bucket_dirty[idx] = true;
        }
        bucket.push_back(std::move(e));
    }

    inline void push_timer(sim_entry&& e) {
        timers.push_back(std::move(e));
        std::ranges::push_heap(timers, timer_min_heap_cmp{});
    }

    inline void record(sim_trace_kind kind, std::uint64_t task_id = 0, error err = {}) {
        if (!trace_enabled) {
            return;
        }
        if (max_trace_events != 0 && trace.size() >= max_trace_events) {
            return;
        }
        trace.push_back(sim_trace_event{
            .seq = next_trace_seq++,
            .when = clk.now(),
            .task_id = task_id,
            .kind = kind,
            .err = err,
        });
    }

    inline void record_nothrow(sim_trace_kind kind, std::uint64_t task_id = 0,
                               error err = {}) noexcept {
#if !MTHREAD_NO_EXCEPTIONS
        try {
#endif
            record(kind, task_id, err);
#if !MTHREAD_NO_EXCEPTIONS
        } catch (...) {
            // Tracing is best-effort during noexcept teardown; stop recording after OOM.
            trace_enabled = false;
        }
#endif
    }

    inline duration sample_fault_delay() noexcept {
        if (faults.max_delay <= duration::zero()) {
            return duration::zero();
        }
        return rng.next_duration(faults.min_delay, faults.max_delay);
    }

    inline void promote_due_timers() {
        const auto now = clk.now();
        while (!timers.empty() && timers.front().due_at <= now) {
            std::ranges::pop_heap(timers, timer_min_heap_cmp{});
            sim_entry e = std::move(timers.back());
            timers.pop_back();
            push_ready(std::move(e));
        }
        for (std::size_t idx = 0; idx < ready.size(); ++idx) {
            if (bucket_dirty[idx]) {
                std::ranges::stable_sort(ready[idx], [](const sim_entry& a, const sim_entry& b) {
                    return a.seq < b.seq;
                });
                bucket_dirty[idx] = false;
            }
        }
    }

    [[nodiscard]] inline bool has_ready() const noexcept {
        return !ready[0].empty() || !ready[1].empty() || !ready[2].empty();
    }

    [[nodiscard]] inline std::optional<time_point> earliest_timer() const noexcept {
        if (timers.empty()) {
            return std::nullopt;
        }
        return timers.front().due_at;
    }

    [[nodiscard]] inline std::size_t pending_non_repeating_count() const noexcept {
        return pending_non_repeating;
    }

    [[nodiscard]] inline std::size_t repeating_count() const noexcept { return repeating; }

    inline void enqueue(priority prio, time_point base_when, duration interval, bool is_repeating,
                        std::shared_ptr<sim_task_shared_base> task,
                        fn::unique_fn<bool() noexcept> run_once, std::uint64_t explicit_id = 0,
                        bool is_internal_thunk = false) {
        const auto delay = sample_fault_delay();
        const time_point now = clk.now();
        const time_point clamped_base = (base_when > now) ? base_when : now;
        const time_point due = (delay > duration::zero())
                                   ? time::saturating_deadline(clamped_base, delay)
                                   : clamped_base;
        const std::uint64_t tid = task ? task->id : explicit_id;
        sim_entry entry{
            .seq = next_entry_seq++,
            .due_at = due,
            .prio = prio,
            .interval = interval,
            .is_repeating = is_repeating,
            .task_id = tid,
            .is_internal_thunk = is_internal_thunk,
            .task = std::move(task),
            .run_once = std::move(run_once),
        };
        note_added(entry);
        if (due <= now) {
            push_ready(std::move(entry));
        } else {
            push_timer(std::move(entry));
        }
        record(sim_trace_kind::scheduled, tid);
    }

    [[nodiscard]] inline bool pop_next(sim_entry& out, bool allow_clock_jump) {
        promote_due_timers();
        if (!has_ready()) {
            if (!allow_clock_jump) {
                return false;
            }
            const auto next = earliest_timer();
            if (!next.has_value()) {
                return false;
            }
            if (*next > clk.now()) {
                clk.advance_to(*next);
                record(sim_trace_kind::clock_advanced);
            }
            promote_due_timers();
        }
        for (int p = 2; p >= 0; --p) {
            auto& bucket = ready[static_cast<std::size_t>(p)];
            if (bucket.empty()) {
                continue;
            }
            const std::size_t window = (faults.reorder_window == 0)
                                           ? bucket.size()
                                           : std::min(faults.reorder_window, bucket.size());
            const std::size_t pick = rng.next_index(window);
            out = std::move(bucket[pick]);
            bucket.erase(bucket.begin() + static_cast<std::ptrdiff_t>(pick));
            note_removed(out);
            return true;
        }
        return false;
    }

    inline void cancel_all_entries() noexcept {
        std::array<std::vector<sim_entry>, 3> local_ready;
        local_ready.swap(ready);
        std::vector<sim_entry> local_timers;
        local_timers.swap(timers);
        pending_non_repeating = 0;
        repeating = 0;
        bucket_dirty = {};

        for (auto& bucket : local_ready) {
            for (auto& e : bucket) {
                if (e.task) {
                    e.task->request_cancel();
                    e.task->finish_cancelled();
                }
                record_nothrow(sim_trace_kind::cancelled, e.task_id, error{errc::cancelled});
                e.run_once = {};
            }
        }
        for (auto& e : local_timers) {
            if (e.task) {
                e.task->request_cancel();
                e.task->finish_cancelled();
            }
            record_nothrow(sim_trace_kind::cancelled, e.task_id, error{errc::cancelled});
            e.run_once = {};
        }
    }

    inline void cancel_repeating_entries() noexcept {
        auto compact = [this](std::vector<sim_entry>& vec) noexcept {
            std::size_t write = 0;
            for (std::size_t i = 0; i < vec.size(); ++i) {
                if (vec[i].is_repeating) {
                    auto doomed = std::move(vec[i]);
                    note_removed(doomed);
                    if (doomed.task) {
                        doomed.task->request_cancel();
                        doomed.task->finish_cancelled();
                    }
                    record_nothrow(sim_trace_kind::cancelled, doomed.task_id,
                                   error{errc::cancelled});
                    doomed.run_once = {};
                } else {
                    if (write != i) {
                        vec[write] = std::move(vec[i]);
                    }
                    ++write;
                }
            }
            while (vec.size() > write) {
                vec.pop_back();
            }
        };
        for (auto& bucket : ready) {
            compact(bucket);
        }
        compact(timers);
        std::ranges::make_heap(timers, timer_min_heap_cmp{});
    }

    inline bool step_one(bool allow_clock_jump) {
        sim_entry entry;
        if (!pop_next(entry, allow_clock_jump)) {
            return false;
        }
        const std::uint64_t tid = entry.task_id;
        const bool cancelled =
            entry.task && (entry.task->cancel_requested || entry.task->stop_src.stop_requested());
        if (cancelled || phase == sim_phase::closed ||
            (entry.is_repeating && phase == sim_phase::closing)) {
            if (entry.task) {
                entry.task->finish_cancelled();
            }
            record(sim_trace_kind::cancelled, tid, error{errc::cancelled});
            entry.run_once = {};
            return true;
        }

        if (faults.drop_rate_ppm > 0 && rng.next_index(max_fault_rate_ppm) < faults.drop_rate_ppm) {
            record(sim_trace_kind::fault_dropped, tid, error{errc::cancelled});
            if (entry.is_repeating && phase == sim_phase::open) {
                const time_point next_due = time::saturating_deadline(clk.now(), entry.interval);
                entry.seq = next_entry_seq++;
                entry.due_at = next_due;
                note_added(entry);
                push_timer(std::move(entry));
            } else {
                if (entry.task) {
                    entry.task->finish_cancelled();
                }
                entry.run_once = {};
            }
            return true;
        }

        // Do not inject synthetic errors into internal coroutine resumption thunks (would
        // masquerade as errc::cancelled via drop_armed instead of delivering injected_error).
        if (!entry.is_internal_thunk && faults.error_rate_ppm > 0 &&
            rng.next_index(max_fault_rate_ppm) < faults.error_rate_ppm) {
            const error e{faults.injected_error};
            record(sim_trace_kind::fault_injected, tid, e);
            if (entry.task) {
                entry.task->finish_error(e);
            }
            entry.run_once = {};
            return true;
        }

        const std::uint64_t prev_id = current_task_id;
        current_task_id = tid;
        if (entry.task) {
            entry.task->state = task_state::running;
        }
        record(sim_trace_kind::started, tid);
        const bool reschedule = entry.run_once();
        current_task_id = prev_id;

        if (entry.is_repeating && reschedule && phase == sim_phase::open && entry.task &&
            !entry.task->cancel_requested && !entry.task->stop_src.stop_requested()) {
            entry.task->state = task_state::pending;
            const time_point next_due = time::saturating_deadline(clk.now(), entry.interval);
            entry.seq = next_entry_seq++;
            entry.due_at = next_due;
            note_added(entry);
            if (next_due <= clk.now()) {
                push_ready(std::move(entry));
            } else {
                push_timer(std::move(entry));
            }
            return true;
        }

        if (entry.task) {
            if (entry.is_repeating && !is_final(entry.task->state)) {
                entry.task->finish_cancelled();
            }
            if (entry.task->state == task_state::completed) {
                record(sim_trace_kind::completed, tid);
            } else if (entry.task->state == task_state::cancelled) {
                record(sim_trace_kind::cancelled, tid, entry.task->err);
            } else if (entry.task->state == task_state::failed) {
                record(sim_trace_kind::failed, tid, entry.task->err);
            }
        } else {
            record(sim_trace_kind::completed, tid);
        }
        entry.run_once = {};
        return true;
    }

    inline result<void> close_graceful() {
        if (current_task_id != 0) {
            return fail(errc::misuse);
        }
        if (phase == sim_phase::closed) {
            return ok();
        }
        phase = sim_phase::closing;
        record(sim_trace_kind::shutdown_close);
        cancel_repeating_entries();
        while (pending_non_repeating_count() > 0) {
            if (!step_one(true)) {
                break;
            }
        }
        phase = sim_phase::closed;
        return ok();
    }

    inline result<void> stop_immediate() noexcept {
        if (current_task_id != 0) {
            phase = sim_phase::closed;
            record_nothrow(sim_trace_kind::shutdown_stop);
            cancel_all_entries();
            return ok();
        }
        if (phase == sim_phase::closed) {
            return ok();
        }
        phase = sim_phase::closed;
        record_nothrow(sim_trace_kind::shutdown_stop);
        cancel_all_entries();
        return ok();
    }
};

struct sim_coro_drop_thunk {
    std::shared_ptr<sim_task_shared<void>> owner;
    void (*fn)(void*, bool) noexcept {nullptr};
    void* arg{nullptr};

    inline sim_coro_drop_thunk(std::shared_ptr<sim_task_shared<void>> task_owner,
                               void (*f)(void*, bool) noexcept, void* a) noexcept
        : owner(std::move(task_owner)), fn(f), arg(a) {}

    inline ~sim_coro_drop_thunk() noexcept {
        if (fn != nullptr) {
            const auto f = std::exchange(fn, nullptr);
            if (!owner || owner->drop_armed) {
                f(arg, true);
            }
        }
    }

    sim_coro_drop_thunk(const sim_coro_drop_thunk&) = delete;
    sim_coro_drop_thunk& operator=(const sim_coro_drop_thunk&) = delete;

    inline sim_coro_drop_thunk(sim_coro_drop_thunk&& other) noexcept
        : owner(std::move(other.owner)), fn(std::exchange(other.fn, nullptr)),
          arg(std::exchange(other.arg, nullptr)) {}

    inline sim_coro_drop_thunk& operator=(sim_coro_drop_thunk&& other) noexcept {
        if (this != &other) {
            if (fn != nullptr) {
                const auto f = std::exchange(fn, nullptr);
                if (!owner || owner->drop_armed) {
                    f(arg, true);
                }
            }
            owner = std::move(other.owner);
            fn = std::exchange(other.fn, nullptr);
            arg = std::exchange(other.arg, nullptr);
        }
        return *this;
    }

    inline void operator()() noexcept {
        if (fn != nullptr) {
            const auto f = std::exchange(fn, nullptr);
            f(arg, false);
        }
    }
};

[[nodiscard]] inline result<void> enqueue_sim_coro_thunk(sim_scheduler_state& sched_st,
                                                         priority prio, time_point when,
                                                         void (*fn)(void*, bool) noexcept,
                                                         void* arg) noexcept {
    if (sched_st.phase != sim_phase::open) {
        return fail(errc::closed);
    }
#if !MTHREAD_NO_EXCEPTIONS
    try {
        auto task_sh = std::make_shared<sim_task_shared<void>>();
        task_sh->id = sched_st.next_task_id++;
        task_sh->drop_armed = false;
        fn::unique_fn<bool() noexcept> run_once{
            [task_sh, thunk = sim_coro_drop_thunk{task_sh, fn, arg}]() mutable noexcept {
                thunk();
                task_sh->finish_void();
                return false;
            }};
        sched_st.enqueue(prio, when, duration::zero(), false, task_sh, std::move(run_once), 0,
                         true);
        task_sh->drop_armed = true;
        return ok();
    } catch (...) {
        return fail(errc::resource_exhausted);
    }
#else
    auto task_sh = std::make_shared<sim_task_shared<void>>();
    task_sh->id = sched_st.next_task_id++;
    task_sh->drop_armed = false;
    fn::unique_fn<bool() noexcept> run_once{
        [task_sh, thunk = sim_coro_drop_thunk{task_sh, fn, arg}]() mutable noexcept {
            thunk();
            task_sh->finish_void();
            return false;
        }};
    sched_st.enqueue(prio, when, duration::zero(), false, task_sh, std::move(run_once), 0, true);
    task_sh->drop_armed = true;
    return ok();
#endif
}

} // namespace mthread::sim_detail

export namespace mthread {

template <typename T> class sim_task {
    friend class sim_scheduler;
    friend class sim_manager;

    inline sim_task(std::shared_ptr<sim_detail::sim_task_shared<T>> shared,
                    std::weak_ptr<sim_detail::sim_scheduler_state> sched) noexcept
        : shared_(std::move(shared)), sched_(std::move(sched)) {}

    [[nodiscard]] inline result<T> consume_ready() {
        if (shared_->value_consumed) {
            return fail(errc::misuse);
        }
        shared_->value_consumed = true;
        if (shared_->state == task_state::cancelled) {
            return fail(errc::cancelled);
        }
        if (shared_->state == task_state::failed) {
            return fail(shared_->err);
        }
        if constexpr (std::is_void_v<T>) {
            return ok();
        } else {
            if (!shared_->value.has_value()) {
                return fail(errc::misuse);
            }
            return ok(std::move(*shared_->value));
        }
    }

public:
    sim_task() = delete;
    sim_task(const sim_task&) = delete;
    sim_task& operator=(const sim_task&) = delete;

    inline sim_task(sim_task&&) noexcept = default;

    inline sim_task& operator=(sim_task&& other) noexcept {
        if (this != &other) {
            if (shared_ && !is_final(shared_->state)) {
                shared_->request_cancel();
            }
            shared_ = std::move(other.shared_);
            sched_ = std::move(other.sched_);
        }
        return *this;
    }

    inline ~sim_task() noexcept {
        if (shared_ && !is_final(shared_->state)) {
            shared_->request_cancel();
        }
    }

    [[nodiscard]] static inline sim_task failed(error err) {
        MTHREAD_REQUIRE(err.is_error());
        auto shared = std::make_shared<sim_detail::sim_task_shared<T>>();
        shared->finish_error(err);
        return sim_task{std::move(shared), {}};
    }

    [[nodiscard]] inline task_state state() const noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return shared_->state;
    }

    [[nodiscard]] inline bool done() const noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return is_final(shared_->state);
    }

    inline void cancel() noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        if (!is_final(shared_->state)) {
            shared_->request_cancel();
        }
    }

    [[nodiscard]] inline result<T> try_get() {
        MTHREAD_REQUIRE(shared_ != nullptr);
        if (!is_final(shared_->state)) {
            return fail(errc::would_block);
        }
        return consume_ready();
    }

    // Deterministically pumps the owning sim_scheduler until this task reaches a final state.
    // Returns errc::misuse if called re-entrantly from this task's own body.
    [[nodiscard]] inline result<T> get(const stop_token& tok = {}) {
        MTHREAD_REQUIRE(shared_ != nullptr);
        while (!is_final(shared_->state)) {
            if (tok.requested()) {
                return fail(errc::cancelled);
            }
            auto sched = sched_.lock();
            if (!sched) {
                return fail(shared_->cancel_requested ? errc::cancelled : errc::misuse);
            }
            if (sched->current_task_id != 0 && sched->current_task_id == shared_->id) {
                return fail(errc::misuse);
            }
            if (!sched->step_one(true)) {
                break;
            }
        }
        if (!is_final(shared_->state)) {
            return fail(shared_->cancel_requested ? errc::cancelled : errc::misuse);
        }
        return consume_ready();
    }

private:
    std::shared_ptr<sim_detail::sim_task_shared<T>> shared_;
    std::weak_ptr<sim_detail::sim_scheduler_state> sched_;
};

class sim_scheduler {
    explicit inline sim_scheduler(std::shared_ptr<sim_detail::sim_scheduler_state> state) noexcept
        : state_(std::move(state)) {}

    [[nodiscard]] static inline sim_scheduler_options
    validate_options(sim_scheduler_options opts) noexcept {
        MTHREAD_REQUIRE(validate_fault_policy(opts.faults).has_value());
        return opts;
    }

public:
    explicit inline sim_scheduler(std::uint64_t seed, sim_scheduler_options opts = {})
        : state_(std::make_shared<sim_detail::sim_scheduler_state>(seed, validate_options(opts))) {}

    inline ~sim_scheduler() noexcept {
        if (state_) {
            (void)state_->stop_immediate();
        }
    }

    sim_scheduler(const sim_scheduler&) = delete;
    sim_scheduler& operator=(const sim_scheduler&) = delete;

    inline sim_scheduler(sim_scheduler&&) noexcept = default;

    inline sim_scheduler& operator=(sim_scheduler&& other) noexcept {
        if (this != &other) {
            if (state_) {
                (void)state_->stop_immediate();
            }
            state_ = std::move(other.state_);
        }
        return *this;
    }

    [[nodiscard]] static inline result<sim_scheduler> create(std::uint64_t seed,
                                                             sim_scheduler_options opts = {}) {
        if (auto v = validate_fault_policy(opts.faults); !v) {
            return fail(v.error());
        }
        return ok(sim_scheduler{std::make_shared<sim_detail::sim_scheduler_state>(seed, opts)});
    }

    template <typename Fn, typename... Args>
        requires(!std::same_as<std::remove_cvref_t<Fn>, priority>) &&
                sim_detail::sim_invocable<Fn, Args...> &&
                (std::is_void_v<typename sim_detail::lazy_sim_return<Fn, Args...>::value_type> ||
                 std::move_constructible<
                     typename sim_detail::lazy_sim_return<Fn, Args...>::value_type>)
    [[nodiscard]] auto run(Fn&& fn, Args&&... args) {
        return run(priority::normal, std::forward<Fn>(fn), std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires sim_detail::sim_invocable<Fn, Args...> &&
                 (std::is_void_v<typename sim_detail::lazy_sim_return<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename sim_detail::lazy_sim_return<Fn, Args...>::value_type>)
    [[nodiscard]] auto run(priority prio, Fn&& fn, Args&&... args)
        -> sim_task<typename sim_detail::lazy_sim_return<Fn, Args...>::value_type> {
        static_assert(
            !std::is_reference_v<typename sim_detail::lazy_sim_return<Fn, Args...>::raw_type>,
            "sim_scheduler::run callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(state_ != nullptr);
        using R = typename sim_detail::lazy_sim_return<Fn, Args...>::value_type;
        if (state_->phase != sim_detail::sim_phase::open) {
            return sim_task<R>::failed(errc::closed);
        }
        auto shared = std::make_shared<sim_detail::sim_task_shared<R>>();
        shared->id = state_->next_task_id++;
        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);
        fn::unique_fn<bool() noexcept> run_once{
            [shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                sim_detail::execute_sim_task<R>(shared, f, a);
                return false;
            }};
        state_->enqueue(prio, state_->clk.now(), duration::zero(), false, shared,
                        std::move(run_once));
        return sim_task<R>{std::move(shared), state_};
    }

    template <typename Rep, typename Period, typename Fn, typename... Args>
        requires sim_detail::sim_invocable<Fn, Args...> &&
                 (std::is_void_v<typename sim_detail::lazy_sim_return<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename sim_detail::lazy_sim_return<Fn, Args...>::value_type>)
    [[nodiscard]] auto run_after(std::chrono::duration<Rep, Period> delay, Fn&& fn,
                                 Args&&... args) {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (delay <= std::chrono::duration<Rep, Period>::zero()) {
            return run(priority::normal, std::forward<Fn>(fn), std::forward<Args>(args)...);
        }
        const auto dur = time::saturating_duration(delay);
        return run_at(time::saturating_deadline(state_->clk.now(), dur), std::forward<Fn>(fn),
                      std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires sim_detail::sim_invocable<Fn, Args...> &&
                 (std::is_void_v<typename sim_detail::lazy_sim_return<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename sim_detail::lazy_sim_return<Fn, Args...>::value_type>)
    [[nodiscard]] auto run_at(time_point when, Fn&& fn, Args&&... args)
        -> sim_task<typename sim_detail::lazy_sim_return<Fn, Args...>::value_type> {
        static_assert(
            !std::is_reference_v<typename sim_detail::lazy_sim_return<Fn, Args...>::raw_type>,
            "sim_scheduler::run_at callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(state_ != nullptr);
        using R = typename sim_detail::lazy_sim_return<Fn, Args...>::value_type;
        if (state_->phase != sim_detail::sim_phase::open) {
            return sim_task<R>::failed(errc::closed);
        }
        auto shared = std::make_shared<sim_detail::sim_task_shared<R>>();
        shared->id = state_->next_task_id++;
        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);
        fn::unique_fn<bool() noexcept> run_once{
            [shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                sim_detail::execute_sim_task<R>(shared, f, a);
                return false;
            }};
        state_->enqueue(priority::normal, when, duration::zero(), false, shared,
                        std::move(run_once));
        return sim_task<R>{std::move(shared), state_};
    }

    template <typename Rep, typename Period, typename Fn, typename... Args>
        requires sim_detail::sim_repeating_invocable<Fn, Args...>
    [[nodiscard]] sim_task<void> run_every(std::chrono::duration<Rep, Period> interval, Fn&& fn,
                                           Args&&... args) {
        using raw_ret = typename sim_detail::lazy_sim_repeating_return<Fn, Args...>::raw_type;
        static_assert(std::is_void_v<raw_ret> || std::same_as<raw_ret, result<void>>,
                      "sim_scheduler::run_every callable must return void or result<void>");
        MTHREAD_REQUIRE(state_ != nullptr);
        if (interval < std::chrono::duration<Rep, Period>::zero()) {
            return sim_task<void>::failed(errc::invalid_argument);
        }
        if (state_->phase != sim_detail::sim_phase::open) {
            return sim_task<void>::failed(errc::closed);
        }
        const auto dur = time::saturating_duration(interval);
        auto shared = std::make_shared<sim_detail::sim_task_shared<void>>();
        shared->id = state_->next_task_id++;
        shared->is_repeating = true;
        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);
        fn::unique_fn<bool() noexcept> run_once{
            [shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                return sim_detail::execute_sim_repeating_tick(shared, f, a);
            }};
        const time_point first_due = time::saturating_deadline(state_->clk.now(), dur);
        state_->enqueue(priority::normal, first_due, dur, true, shared, std::move(run_once));
        return sim_task<void>{std::move(shared), state_};
    }

    template <typename Fn, typename... Args>
        requires(!std::same_as<std::remove_cvref_t<Fn>, priority>) &&
                sim_detail::sim_invocable<Fn, Args...>
    [[nodiscard]] result<void> post(Fn&& fn, Args&&... args) {
        return post(priority::normal, std::forward<Fn>(fn), std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires sim_detail::sim_invocable<Fn, Args...>
    [[nodiscard]] result<void> post(priority prio, Fn&& fn, Args&&... args) {
        static_assert(std::is_void_v<typename sim_detail::lazy_sim_return<Fn, Args...>::raw_type>,
                      "sim_scheduler::post requires a callable returning void");
        MTHREAD_REQUIRE(state_ != nullptr);
        if (state_->phase != sim_detail::sim_phase::open) {
            return fail(errc::closed);
        }
        const std::uint64_t tid = state_->next_task_id++;
        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);
        fn::unique_fn<bool() noexcept> run_once{[f = std::move(bound_fn),
                                                 a = std::move(bound_args)]() mutable noexcept {
#if !MTHREAD_NO_EXCEPTIONS
            try {
#endif
                if constexpr (std::invocable<std::decay_t<Fn>, stop_token, std::decay_t<Args>...>) {
                    std::apply(
                        [&](auto&&... xs) {
                            std::invoke(std::move(f), stop_token{},
                                        std::forward<decltype(xs)>(xs)...);
                        },
                        std::move(a));
                } else {
                    std::apply(
                        [&](auto&&... xs) {
                            std::invoke(std::move(f), std::forward<decltype(xs)>(xs)...);
                        },
                        std::move(a));
                }
#if !MTHREAD_NO_EXCEPTIONS
                // NOLINTNEXTLINE(bugprone-empty-catch) -- fire-and-forget post() must stay noexcept
            } catch (...) {
                // Fire-and-forget post cannot propagate exceptions.
            }
#endif
            return false;
        }};
        state_->enqueue(prio, state_->clk.now(), duration::zero(), false, nullptr,
                        std::move(run_once), tid);
        return ok();
    }

    // Fire-and-forget scheduled post (no sim_task handle returned so discarding never cancels).
    template <typename Fn, typename... Args>
        requires sim_detail::sim_invocable<Fn, Args...>
    [[nodiscard]] result<void> post_at(time_point when, priority prio, Fn&& fn, Args&&... args) {
        static_assert(std::is_void_v<typename sim_detail::lazy_sim_return<Fn, Args...>::raw_type>,
                      "sim_scheduler::post_at requires a callable returning void");
        MTHREAD_REQUIRE(state_ != nullptr);
        if (state_->phase != sim_detail::sim_phase::open) {
            return fail(errc::closed);
        }
        const std::uint64_t tid = state_->next_task_id++;
        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);
        fn::unique_fn<bool() noexcept> run_once{[f = std::move(bound_fn),
                                                 a = std::move(bound_args)]() mutable noexcept {
#if !MTHREAD_NO_EXCEPTIONS
            try {
#endif
                if constexpr (std::invocable<std::decay_t<Fn>, stop_token, std::decay_t<Args>...>) {
                    std::apply(
                        [&](auto&&... xs) {
                            std::invoke(std::move(f), stop_token{},
                                        std::forward<decltype(xs)>(xs)...);
                        },
                        std::move(a));
                } else {
                    std::apply(
                        [&](auto&&... xs) {
                            std::invoke(std::move(f), std::forward<decltype(xs)>(xs)...);
                        },
                        std::move(a));
                }
#if !MTHREAD_NO_EXCEPTIONS
                // NOLINTNEXTLINE(bugprone-empty-catch) -- keep post_at() noexcept
            } catch (...) {
                // Fire-and-forget post_at cannot propagate exceptions.
            }
#endif
            return false;
        }};
        state_->enqueue(prio, when, duration::zero(), false, nullptr, std::move(run_once), tid);
        return ok();
    }

    [[nodiscard]] inline bool step() {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->step_one(true);
    }

    // Runs one ready or currently-due task without jumping sim_clock forward.
    [[nodiscard]] inline bool step_now() {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->step_one(false);
    }

    // Runs ready and scheduled tasks until no non-repeating tasks remain.
    // Active run_every registrations never cause run_until_idle() to loop forever.
    [[nodiscard]] inline result<void> run_until_idle() {
        MTHREAD_REQUIRE(state_ != nullptr);
        while (state_->pending_non_repeating_count() > 0) {
            if (!state_->step_one(true)) {
                break;
            }
        }
        return ok();
    }

    [[nodiscard]] inline result<void> run_for(duration delta) {
        MTHREAD_REQUIRE(state_ != nullptr);
        const time_point target = (delta <= duration::zero())
                                      ? state_->clk.now()
                                      : time::saturating_deadline(state_->clk.now(), delta);
        return run_until(target);
    }

    [[nodiscard]] inline result<void> run_until(time_point target) {
        MTHREAD_REQUIRE(state_ != nullptr);
        while (true) {
            if (state_->step_one(false)) {
                continue;
            }
            const auto next = state_->earliest_timer();
            if (!next.has_value() || *next > target) {
                break;
            }
            state_->clk.advance_to(*next);
            state_->record(sim_trace_kind::clock_advanced);
        }
        if (target > state_->clk.now()) {
            state_->clk.advance_to(target);
            state_->record(sim_trace_kind::clock_advanced);
        }
        return ok();
    }

    [[nodiscard]] inline result<void> set_fault_policy(fault_policy p) noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (auto v = validate_fault_policy(p); !v) {
            return fail(v.error());
        }
        state_->faults = p;
        return ok();
    }

    [[nodiscard]] inline const fault_policy& faults() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->faults;
    }

    [[nodiscard]] inline result<void> close() {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->close_graceful();
    }

    [[nodiscard]] inline result<void> stop() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->stop_immediate();
    }

    [[nodiscard]] inline std::uint64_t seed() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->seed;
    }

    [[nodiscard]] inline sim_clock& clock() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->clk;
    }

    [[nodiscard]] inline const sim_clock& clock() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->clk;
    }

    [[nodiscard]] inline const std::vector<sim_trace_event>& trace() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->trace;
    }

    inline void clear_trace() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        state_->trace.clear();
    }

    inline void set_trace_enabled(bool enabled) noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        state_->trace_enabled = enabled;
    }

    [[nodiscard]] inline std::size_t pending_count() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->pending_non_repeating_count();
    }

    [[nodiscard]] inline std::size_t repeating_count() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->repeating_count();
    }

    [[nodiscard]] inline bool has_ready() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (state_->has_ready()) {
            return true;
        }
        const auto now = state_->clk.now();
        return std::ranges::any_of(
            state_->timers, [now](const sim_detail::sim_entry& e) { return e.due_at <= now; });
    }

    [[nodiscard]] inline std::optional<time_point> next_timer_at() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->earliest_timer();
    }

    [[nodiscard]] inline bool in_task() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->current_task_id != 0;
    }

    [[nodiscard]] inline bool is_open() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->phase == sim_detail::sim_phase::open;
    }

private:
    friend class sim_manager;

    std::shared_ptr<sim_detail::sim_scheduler_state> state_;
};

} // namespace mthread
