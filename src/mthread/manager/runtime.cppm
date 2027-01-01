module;
#include <mthread/macros.hpp>

export module mthread.manager:runtime;

import std;
import mthread.core;
import mthread.sync;
import mthread.exec;
#if MTHREAD_ENABLE_CORO
import mthread.coro;
#endif
import :topology;
import :options;
import :tracking;
import :admission;
import :shutdown;
#if MTHREAD_ENABLE_CORO
import :coro;
#endif

export namespace mthread {

// Optional leaf policy layer over worker_pool and public sync primitives.
// Everything the manager does can be reproduced by hand using public APIs.
class manager {
    inline manager(std::shared_ptr<manager_detail::manager_state> state, worker_pool compute,
                   std::optional<worker_pool> blocking = std::nullopt) noexcept
        : state_(std::move(state)), compute_(std::move(compute)), blocking_(std::move(blocking)) {}

    [[nodiscard]] static inline std::pair<std::size_t, std::size_t>
    resolved_compute_count(const manager_options& opts) noexcept {
        const std::size_t hw = std::max<std::size_t>(1, std::thread::hardware_concurrency());
        const std::size_t c = (opts.compute_threads == 0) ? hw : opts.compute_threads;
        return {c, hw};
    }

    struct init_plan {
        std::size_t compute_count;
        pool_options compute_opts;
        pool_options blocking_opts;
    };

    [[nodiscard]] static inline init_plan build_init_plan(const manager_options& opts) noexcept {
        const auto [compute_count, hw] = resolved_compute_count(opts);
        const auto [comp_opts, block_opts] = resolve_topology_options(opts, hw);
        return init_plan{
            .compute_count = compute_count,
            .compute_opts = comp_opts,
            .blocking_opts = block_opts,
        };
    }

    inline manager(const manager_options& opts, init_plan plan)
        : state_(std::make_shared<manager_detail::manager_state>(
              manager_detail::next_manager_owner_id())),
          compute_(plan.compute_count, plan.compute_opts) {
        if (opts.blocking_threads > 0) {
            blocking_.emplace(opts.blocking_threads, plan.blocking_opts);
        }
    }

    template <typename Fn, typename... Args>
    [[nodiscard]] auto admit_and_run(const task_class& cls, deadline d, bool try_only,
                                     const stop_token& caller_tok, Fn&& fn, Args&&... args)
        -> result<task<typename manager_detail::invoke_meta<Fn, Args...>::value_type>> {
        static_assert(
            !std::is_reference_v<typename manager_detail::invoke_meta<Fn, Args...>::raw_type>,
            "manager::run callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(state_ != nullptr);
        auto permit = manager_detail::acquire_class_permit(
            *state_, cls.sem_, cls.owner_id_, d, try_only,
            manager_detail::in_any_worker(compute_, blocking_), caller_tok);
        if (!permit) {
            return fail(permit.error());
        }
        // Check root_stop before try_enter_submit() to close the window between
        // stop_manager() signalling root_stop and transitioning phase to stopping.
        if (!try_only && (caller_tok.requested() || state_->root_stop.stop_requested())) {
            return fail(errc::cancelled);
        }
        if (!state_->try_enter_submit()) {
            // Strict precedence: cancelled > closed.
            if (!try_only && (caller_tok.requested() || state_->root_stop.stop_requested())) {
                return fail(errc::cancelled);
            }
            return fail(errc::closed);
        }
        auto wrapped = manager_detail::make_admitted_wrapper(
            state_, std::move(*permit), std::forward<Fn>(fn), std::forward<Args>(args)...);
        return ok(compute_.run(priority::normal, std::move(wrapped)));
    }

public:
    inline manager() : manager(manager_options{}) {}

    explicit inline manager(manager_options opts) : manager(opts, build_init_plan(opts)) {}

    // Move-in pool adoption (Decision #18): the manager owns shutdown.
    explicit inline manager(worker_pool&& adopted)
        : state_(std::make_shared<manager_detail::manager_state>(
              manager_detail::next_manager_owner_id())),
          compute_(std::move(adopted)) {}

    inline ~manager() noexcept {
        if (state_) {
            (void)manager_detail::stop_manager(*state_, compute_, blocking_);
        }
    }

    manager(const manager&) = delete;
    manager& operator=(const manager&) = delete;

    inline manager(manager&&) noexcept = default;

    inline manager& operator=(manager&& other) noexcept {
        if (this != &other) {
            if (state_) {
                (void)manager_detail::stop_manager(*state_, compute_, blocking_);
            }
            state_ = std::move(other.state_);
            compute_ = std::move(other.compute_);
            blocking_ = std::move(other.blocking_);
        }
        return *this;
    }

    [[nodiscard]] static inline result<manager> create(manager_options opts = {}) {
        const auto [compute_count, hw] = resolved_compute_count(opts);
        const auto [comp_opts, block_opts] = resolve_topology_options(opts, hw);

        auto pool_res = worker_pool::create(compute_count, comp_opts);
        if (!pool_res) {
            return fail(pool_res.error());
        }

        std::optional<worker_pool> blocking_pool;
        if (opts.blocking_threads > 0) {
            auto block_res = worker_pool::create(opts.blocking_threads, block_opts);
            if (!block_res) {
                (void)pool_res->stop();
                return fail(block_res.error());
            }
            blocking_pool.emplace(std::move(*block_res));
        }

        auto state = std::make_shared<manager_detail::manager_state>(
            manager_detail::next_manager_owner_id());
        return ok(manager{std::move(state), std::move(*pool_res), std::move(blocking_pool)});
    }

    [[nodiscard]] static inline result<manager> create(worker_pool&& adopted) {
        auto state = std::make_shared<manager_detail::manager_state>(
            manager_detail::next_manager_owner_id());
        return ok(manager{std::move(state), std::move(adopted)});
    }

    // Escape hatches: underlying public objects a user can construct by hand.
    [[nodiscard]] inline worker_pool& compute() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return compute_;
    }

    [[nodiscard]] inline bool has_blocking() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return blocking_.has_value();
    }

    [[nodiscard]] inline worker_pool& blocking() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        MTHREAD_REQUIRE(blocking_.has_value());
        return *blocking_;
    }

    [[nodiscard]] inline stop_token token() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->root_stop.token();
    }

    // Per-class admission control (M2) backed by mthread::limit.
    [[nodiscard]] inline result<task_class> add_class(std::size_t max_concurrent) {
        MTHREAD_REQUIRE(state_ != nullptr);
        auto lim_res = limit::create(max_concurrent);
        if (!lim_res) {
            return fail(lim_res.error());
        }
        return ok(task_class{std::make_shared<limit>(std::move(*lim_res)), state_->owner_id});
    }

    // Tracked submission mirroring worker_pool verbs (Decision #16).
    template <typename Fn, typename... Args>
        requires(!std::same_as<std::remove_cvref_t<Fn>, priority>) &&
                (!std::same_as<std::remove_cvref_t<Fn>, task_class>) &&
                manager_detail::manager_invocable<Fn, Args...> &&
                (std::is_void_v<typename manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                 std::move_constructible<
                     typename manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run(Fn&& fn, Args&&... args) {
        return run(priority::normal, std::forward<Fn>(fn), std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires manager_detail::manager_invocable<Fn, Args...> &&
                 (std::is_void_v<typename manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run(priority prio, Fn&& fn, Args&&... args)
        -> task<typename manager_detail::invoke_meta<Fn, Args...>::value_type> {
        static_assert(
            !std::is_reference_v<typename manager_detail::invoke_meta<Fn, Args...>::raw_type>,
            "manager::run callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(state_ != nullptr);
        using R = typename manager_detail::invoke_meta<Fn, Args...>::value_type;
        if (!state_->try_enter_submit()) {
            return task<R>::failed(errc::closed);
        }
        auto wrapped = manager_detail::make_tracked_wrapper(state_, std::forward<Fn>(fn),
                                                            std::forward<Args>(args)...);
        return compute_.run(prio, std::move(wrapped));
    }

    // Admission-controlled submission (M2): blocks at submit time until a permit is available.
    template <typename Fn, typename... Args>
        requires(!std::same_as<std::remove_cvref_t<Fn>, stop_token>) &&
                manager_detail::manager_invocable<Fn, Args...> &&
                (std::is_void_v<typename manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                 std::move_constructible<
                     typename manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run(const task_class& cls, Fn&& fn, Args&&... args) {
        return admit_and_run(cls, deadline::never(), false, {}, std::forward<Fn>(fn),
                             std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires manager_detail::manager_invocable<Fn, Args...> &&
                 (std::is_void_v<typename manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run(const task_class& cls, const stop_token& tok, Fn&& fn, Args&&... args) {
        return admit_and_run(cls, deadline::never(), false, tok, std::forward<Fn>(fn),
                             std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires(!std::same_as<std::remove_cvref_t<Fn>, stop_token>) &&
                manager_detail::manager_invocable<Fn, Args...> &&
                (std::is_void_v<typename manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                 std::move_constructible<
                     typename manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run_in(deadline d, const task_class& cls, Fn&& fn, Args&&... args) {
        return admit_and_run(cls, d, false, {}, std::forward<Fn>(fn), std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires manager_detail::manager_invocable<Fn, Args...> &&
                 (std::is_void_v<typename manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run_in(deadline d, const task_class& cls, const stop_token& tok, Fn&& fn,
                              Args&&... args) {
        return admit_and_run(cls, d, false, tok, std::forward<Fn>(fn), std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires manager_detail::manager_invocable<Fn, Args...> &&
                 (std::is_void_v<typename manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto try_run(const task_class& cls, Fn&& fn, Args&&... args) {
        return admit_and_run(cls, deadline::never(), true, {}, std::forward<Fn>(fn),
                             std::forward<Args>(args)...);
    }

    // Blocking-pool submission (M2).
    template <typename Fn, typename... Args>
        requires(!std::same_as<std::remove_cvref_t<Fn>, priority>) &&
                manager_detail::manager_invocable<Fn, Args...> &&
                (std::is_void_v<typename manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                 std::move_constructible<
                     typename manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run_blocking(Fn&& fn, Args&&... args) {
        return run_blocking(priority::normal, std::forward<Fn>(fn), std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires manager_detail::manager_invocable<Fn, Args...> &&
                 (std::is_void_v<typename manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run_blocking(priority prio, Fn&& fn, Args&&... args)
        -> task<typename manager_detail::invoke_meta<Fn, Args...>::value_type> {
        static_assert(
            !std::is_reference_v<typename manager_detail::invoke_meta<Fn, Args...>::raw_type>,
            "manager::run_blocking callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(state_ != nullptr);
        using R = typename manager_detail::invoke_meta<Fn, Args...>::value_type;
        if (!blocking_.has_value()) {
            return task<R>::failed(errc::misuse);
        }
        if (!state_->try_enter_submit()) {
            return task<R>::failed(errc::closed);
        }
        auto wrapped = manager_detail::make_tracked_wrapper(state_, std::forward<Fn>(fn),
                                                            std::forward<Args>(args)...);
        return blocking_->run(prio, std::move(wrapped));
    }

    template <typename Rep, typename Period, typename Fn, typename... Args>
        requires manager_detail::manager_invocable<Fn, Args...> &&
                 (std::is_void_v<typename manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run_after(std::chrono::duration<Rep, Period> delay, Fn&& fn,
                                 Args&&... args) {
        static_assert(
            !std::is_reference_v<typename manager_detail::invoke_meta<Fn, Args...>::raw_type>,
            "manager::run_after callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(state_ != nullptr);
        using R = typename manager_detail::invoke_meta<Fn, Args...>::value_type;
        if (!state_->try_enter_submit()) {
            return task<R>::failed(errc::closed);
        }
        auto wrapped = manager_detail::make_tracked_wrapper(state_, std::forward<Fn>(fn),
                                                            std::forward<Args>(args)...);
        return compute_.run_after(delay, std::move(wrapped));
    }

    template <typename Fn, typename... Args>
        requires manager_detail::manager_invocable<Fn, Args...> &&
                 (std::is_void_v<typename manager_detail::invoke_meta<Fn, Args...>::value_type> ||
                  std::move_constructible<
                      typename manager_detail::invoke_meta<Fn, Args...>::value_type>)
    [[nodiscard]] auto run_at(time_point when, Fn&& fn, Args&&... args)
        -> task<typename manager_detail::invoke_meta<Fn, Args...>::value_type> {
        static_assert(
            !std::is_reference_v<typename manager_detail::invoke_meta<Fn, Args...>::raw_type>,
            "manager::run_at callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(state_ != nullptr);
        using R = typename manager_detail::invoke_meta<Fn, Args...>::value_type;
        if (!state_->try_enter_submit()) {
            return task<R>::failed(errc::closed);
        }
        auto wrapped = manager_detail::make_tracked_wrapper(state_, std::forward<Fn>(fn),
                                                            std::forward<Args>(args)...);
        return compute_.run_at(when, std::move(wrapped));
    }

    // Repeating ticks only count as in-flight while executing, so registrations never block
    // wait_idle() and stop when close(), stop(), or shutdown_in() begins.
    template <typename Rep, typename Period, typename Fn, typename... Args>
        requires manager_detail::manager_repeating_invocable<Fn, Args...>
    [[nodiscard]] task<void> run_every(std::chrono::duration<Rep, Period> interval, Fn&& fn,
                                       Args&&... args) {
        MTHREAD_REQUIRE(state_ != nullptr);
        const bool open = state_->counts.with([](const manager_detail::tracking_counts& c) {
            return c.phase == manager_detail::lifecycle_phase::open;
        });
        if (!open) {
            return task<void>::failed(errc::closed);
        }
        auto wrapped = manager_detail::make_repeating_wrapper(state_, std::forward<Fn>(fn),
                                                              std::forward<Args>(args)...);
        return compute_.run_every(interval, std::move(wrapped));
    }

    template <typename Fn, typename... Args>
        requires manager_detail::manager_invocable<Fn, Args...>
    [[nodiscard]] result<void> post(Fn&& fn, Args&&... args) {
        static_assert(std::is_void_v<typename manager_detail::invoke_meta<Fn, Args...>::raw_type>,
                      "manager::post requires a callable returning void");
        MTHREAD_REQUIRE(state_ != nullptr);
        if (!state_->try_enter_submit()) {
            return fail(errc::closed);
        }
        auto wrapped = manager_detail::make_tracked_wrapper(state_, std::forward<Fn>(fn),
                                                            std::forward<Args>(args)...);
        return compute_.post(std::move(wrapped));
    }

    template <typename Fn>
        requires std::invocable<Fn&, task_scope&>
    result<void> scope(Fn&& fn) {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (manager_detail::in_any_worker(compute_, blocking_)) {
            return fail(errc::misuse);
        }
        if (!state_->try_enter_submit()) {
            return fail(errc::closed);
        }
        manager_detail::in_flight_guard guard{state_};
        return compute_.scope(std::forward<Fn>(fn));
    }

    [[nodiscard]] inline std::size_t in_flight() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->snapshot_in_flight();
    }

    [[nodiscard]] inline result<void> wait_idle(const stop_token& tok = {}) {
        return wait_idle_in(deadline::never(), tok);
    }

    [[nodiscard]] inline result<void> wait_idle_in(deadline d, const stop_token& tok = {}) {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (manager_detail::in_any_worker(compute_, blocking_)) {
            return fail(errc::misuse);
        }
        return state_->wait_idle_in(d, tok);
    }

    // Lifecycle mirroring worker_pool plus bounded shutdown_in (Decisions #13 and #19).
    [[nodiscard]] inline result<void> close() {
        MTHREAD_REQUIRE(state_ != nullptr);
        return manager_detail::close_manager(*state_, compute_, blocking_);
    }

    [[nodiscard]] inline result<void> stop() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return manager_detail::stop_manager(*state_, compute_, blocking_);
    }

    [[nodiscard]] inline result<void> shutdown_in(deadline d) {
        MTHREAD_REQUIRE(state_ != nullptr);
        return manager_detail::shutdown_manager_in(*state_, compute_, blocking_, d);
    }

#if MTHREAD_ENABLE_CORO
    // M4 Coroutine Runtime (additive, Manual-Equivalence compliant).
    template <typename T> [[nodiscard]] task<T> run(priority prio, co_task<T> task) {
        MTHREAD_REQUIRE(state_ != nullptr);
        return manager_detail::make_manager_coro_task(state_, compute_, prio, std::move(task));
    }

    template <typename T> [[nodiscard]] task<T> run(co_task<T> task) {
        MTHREAD_REQUIRE(state_ != nullptr);
        return manager_detail::make_manager_coro_task(state_, compute_, priority::normal,
                                                      std::move(task));
    }

    [[nodiscard]] inline ::mthread::strand strand() {
        MTHREAD_REQUIRE(state_ != nullptr);
        return manager_detail::make_manager_strand(compute_);
    }

    // Returns an async_scope linked to token(); pre-closed if shutdown has already begun.
    // Note: scope coroutines are NOT counted in in_flight()/wait_idle(), but close()/stop()/
    // shutdown_in() always drain or cancel-and-join live scopes before pools stop.
    [[nodiscard]] inline ::mthread::async_scope async_scope() {
        MTHREAD_REQUIRE(state_ != nullptr);
        return manager_detail::make_manager_async_scope(state_, compute_);
    }
#endif

private:
    std::shared_ptr<manager_detail::manager_state> state_;
    worker_pool compute_;
    std::optional<worker_pool> blocking_{};
};

} // namespace mthread
