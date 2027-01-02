module;
#include <mthread/macros.hpp>

export module mthread.exec:worker_pool;

import std;
import mthread.core;
import mthread.time;
import mthread.fn;
import :task;
import :scope;

export namespace mthread {

enum class pool_state : std::uint8_t {
    open,
    closing,
    closed,
};

enum class priority : std::uint8_t {
    low = 0,
    normal = 1,
    high = 2,
};

enum class affinity_policy : std::uint8_t {
    none,
    round_robin,
};

struct pool_options {
    affinity_policy affinity{affinity_policy::none};
    std::size_t affinity_offset{0}; // start index within allowed OS CPUs
    std::size_t affinity_count{0};  // 0 = all allowed OS CPUs
};

} // namespace mthread

namespace mthread::exec {

enum class shutdown_mode : std::uint8_t {
    graceful_close,
    immediate_stop,
    destructor,
};

[[nodiscard]] MTHREAD_EXEC_API std::shared_ptr<pool_shared>
create_pool_shared(std::size_t requested_threads, bool allow_partial, pool_options opts = {});

[[nodiscard]] MTHREAD_EXEC_API bool is_pool_open(const pool_shared& pool) noexcept;
[[nodiscard]] MTHREAD_EXEC_API error pool_closed_error(pool_shared& pool) noexcept;
[[nodiscard]] MTHREAD_EXEC_API pool_state pool_snapshot_state(pool_shared& pool) noexcept;
[[nodiscard]] MTHREAD_EXEC_API std::size_t pool_thread_count(const pool_shared& pool) noexcept;
[[nodiscard]] MTHREAD_EXEC_API bool is_in_pool_worker(const pool_shared& pool) noexcept;
[[nodiscard]] MTHREAD_EXEC_API result<void> can_start_pool_scope(pool_shared& pool) noexcept;
MTHREAD_EXEC_API result<void> shutdown_pool(pool_shared& pool, shutdown_mode mode) noexcept;

[[nodiscard]] MTHREAD_EXEC_API result<void>
enqueue_scheduled(const std::shared_ptr<pool_shared>& pool, time_point run_at,
                  time_point enqueued_at, std::shared_ptr<task_shared_base> task_shared,
                  fn::unique_fn<bool() noexcept> run_once);

[[nodiscard]] MTHREAD_EXEC_API result<void>
enqueue_repeating(const std::shared_ptr<pool_shared>& pool, duration interval,
                  time_point enqueued_at, std::shared_ptr<task_shared_base> task_shared,
                  fn::unique_fn<bool() noexcept> run_once);

} // namespace mthread::exec

export namespace mthread {

class worker_pool {
    template <typename R> [[nodiscard]] static task<R> make_failed_task(error err) {
        return task<R>::failed(err);
    }

    explicit inline worker_pool(std::shared_ptr<exec::pool_shared> shared) noexcept
        : shared_(std::move(shared)) {}

public:
    inline worker_pool()
        : worker_pool(std::max<std::size_t>(1, std::thread::hardware_concurrency())) {}

    explicit inline worker_pool(std::size_t threads, pool_options opts = {})
        : shared_(exec::create_pool_shared(std::max<std::size_t>(1, threads), true, opts)) {}

    inline ~worker_pool() noexcept {
        if (shared_) {
            (void)exec::shutdown_pool(*shared_, exec::shutdown_mode::destructor);
        }
    }

    worker_pool(const worker_pool&) = delete;
    worker_pool& operator=(const worker_pool&) = delete;

    inline worker_pool(worker_pool&&) noexcept = default;

    inline worker_pool& operator=(worker_pool&& other) noexcept {
        if (this != &other) {
            if (shared_) {
                (void)exec::shutdown_pool(*shared_, exec::shutdown_mode::destructor);
            }
            shared_ = std::move(other.shared_);
        }
        return *this;
    }

    [[nodiscard]] static inline result<worker_pool> create(std::size_t threads,
                                                           pool_options opts = {}) {
        if (threads == 0) {
            return fail(errc::invalid_argument);
        }
        auto shared = exec::create_pool_shared(threads, false, opts);
        if (!shared) {
            return fail(errc::resource_exhausted);
        }
        return ok(worker_pool{std::move(shared)});
    }

    template <typename Fn, typename... Args>
        requires(!std::same_as<std::remove_cvref_t<Fn>, priority>) &&
                exec::task_invocable<Fn, Args...> &&
                (std::is_void_v<exec::task_value_t<Fn, Args...>> ||
                 std::move_constructible<exec::task_value_t<Fn, Args...>>)
    [[nodiscard]] auto run(Fn&& fn, Args&&... args) {
        return run(priority::normal, std::forward<Fn>(fn), std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires exec::task_invocable<Fn, Args...> &&
                 (std::is_void_v<exec::task_value_t<Fn, Args...>> ||
                  std::move_constructible<exec::task_value_t<Fn, Args...>>)
    [[nodiscard]] auto run(priority prio, Fn&& fn, Args&&... args)
        -> task<exec::task_value_t<Fn, Args...>> {
        static_assert(!std::is_reference_v<exec::task_raw_return_t<Fn, Args...>>,
                      "worker_pool::run callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(shared_ != nullptr);
        using R = exec::task_value_t<Fn, Args...>;
        if (!exec::is_pool_open(*shared_)) {
            return make_failed_task<R>(exec::pool_closed_error(*shared_));
        }

        auto t_shared = std::make_shared<exec::task_shared<R>>();
        t_shared->state = task_state::pending;

        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);

        fn::unique_fn<bool() noexcept> run_once{
            [t_shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                exec::execute_task_body<R>(t_shared, f, a);
                return false;
            }};

        auto res = exec::enqueue_ready(shared_, prio, clock::now(), t_shared, std::move(run_once));
        if (!res) {
            t_shared->finish_error(res.error());
        }
        return task<R>{std::move(t_shared)};
    }

    template <typename Rep, typename Period, typename Fn, typename... Args>
        requires exec::task_invocable<Fn, Args...> &&
                 (std::is_void_v<exec::task_value_t<Fn, Args...>> ||
                  std::move_constructible<exec::task_value_t<Fn, Args...>>)
    [[nodiscard]] auto run_after(std::chrono::duration<Rep, Period> delay, Fn&& fn,
                                 Args&&... args) {
        MTHREAD_REQUIRE(shared_ != nullptr);
        if (delay <= std::chrono::duration<Rep, Period>::zero()) {
            return run(priority::normal, std::forward<Fn>(fn), std::forward<Args>(args)...);
        }
        const auto now = clock::now();
        const auto dur = time::saturating_duration(delay);
        const auto when = time::saturating_deadline(now, dur);
        using R = exec::task_value_t<Fn, Args...>;
        if (!exec::is_pool_open(*shared_)) {
            return make_failed_task<R>(exec::pool_closed_error(*shared_));
        }
        auto t_shared = std::make_shared<exec::task_shared<R>>();
        t_shared->state = task_state::pending;
        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);
        fn::unique_fn<bool() noexcept> run_once{
            [t_shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                exec::execute_task_body<R>(t_shared, f, a);
                return false;
            }};
        auto res = exec::enqueue_scheduled(shared_, when, now, t_shared, std::move(run_once));
        if (!res) {
            t_shared->finish_error(res.error());
        }
        return task<R>{std::move(t_shared)};
    }

    template <typename Fn, typename... Args>
        requires exec::task_invocable<Fn, Args...> &&
                 (std::is_void_v<exec::task_value_t<Fn, Args...>> ||
                  std::move_constructible<exec::task_value_t<Fn, Args...>>)
    [[nodiscard]] auto run_at(time_point when, Fn&& fn, Args&&... args)
        -> task<exec::task_value_t<Fn, Args...>> {
        static_assert(!std::is_reference_v<exec::task_raw_return_t<Fn, Args...>>,
                      "worker_pool::run_at callable cannot return a reference; return by value");
        MTHREAD_REQUIRE(shared_ != nullptr);
        using R = exec::task_value_t<Fn, Args...>;
        if (!exec::is_pool_open(*shared_)) {
            return make_failed_task<R>(exec::pool_closed_error(*shared_));
        }
        const auto now = clock::now();
        if (when <= now) {
            return run(priority::normal, std::forward<Fn>(fn), std::forward<Args>(args)...);
        }

        auto t_shared = std::make_shared<exec::task_shared<R>>();
        t_shared->state = task_state::pending;

        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);

        fn::unique_fn<bool() noexcept> run_once{
            [t_shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                exec::execute_task_body<R>(t_shared, f, a);
                return false;
            }};

        auto res = exec::enqueue_scheduled(shared_, when, now, t_shared, std::move(run_once));
        if (!res) {
            t_shared->finish_error(res.error());
        }
        return task<R>{std::move(t_shared)};
    }

    template <typename Rep, typename Period, typename Fn, typename... Args>
        requires exec::repeating_invocable<Fn, Args...>
    [[nodiscard]] task<void> run_every(std::chrono::duration<Rep, Period> interval, Fn&& fn,
                                       Args&&... args) {
        using raw_ret = exec::repeating_raw_return_t<Fn, Args...>;
        static_assert(std::is_void_v<raw_ret> || std::same_as<raw_ret, result<void>>,
                      "worker_pool::run_every callable must return void or result<void>");
        MTHREAD_REQUIRE(shared_ != nullptr);
        if (interval < std::chrono::duration<Rep, Period>::zero()) {
            return make_failed_task<void>(errc::invalid_argument);
        }
        if (!exec::is_pool_open(*shared_)) {
            return make_failed_task<void>(exec::pool_closed_error(*shared_));
        }

        const auto dur = time::saturating_duration(interval);
        auto t_shared = std::make_shared<exec::task_shared<void>>();
        t_shared->state = task_state::pending;
        t_shared->is_repeating = true;

        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);

        fn::unique_fn<bool() noexcept> run_once{
            [t_shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                return exec::execute_repeating_tick(t_shared, f, a);
            }};

        auto res =
            exec::enqueue_repeating(shared_, dur, clock::now(), t_shared, std::move(run_once));
        if (!res) {
            t_shared->finish_error(res.error());
        }
        return task<void>{std::move(t_shared)};
    }

    template <typename Fn, typename... Args>
        requires(!std::same_as<std::remove_cvref_t<Fn>, priority>) &&
                exec::task_invocable<Fn, Args...>
    [[nodiscard]] result<void> post(Fn&& fn, Args&&... args) {
        return post(priority::normal, std::forward<Fn>(fn), std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires exec::task_invocable<Fn, Args...>
    [[nodiscard]] result<void> post(priority prio, Fn&& fn, Args&&... args) {
        static_assert(std::is_void_v<exec::task_raw_return_t<Fn, Args...>>,
                      "worker_pool::post requires a callable returning void");
        MTHREAD_REQUIRE(shared_ != nullptr);
        if (!exec::is_pool_open(*shared_)) {
            return fail(exec::pool_closed_error(*shared_));
        }

        auto t_shared = std::make_shared<exec::task_shared<void>>();
        t_shared->state = task_state::pending;

        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);

        fn::unique_fn<bool() noexcept> run_once{
            [t_shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                exec::execute_task_body<void>(t_shared, f, a);
                return false;
            }};

        return exec::enqueue_ready(shared_, prio, clock::now(), t_shared, std::move(run_once));
    }

    // Fire-and-forget scheduled post: unlike run_at(), no task handle is returned, so callers do
    // not cancel the timer by discarding a handle. Used by coroutine timers (coro_scheduler).
    template <typename Fn, typename... Args>
        requires exec::task_invocable<Fn, Args...>
    [[nodiscard]] result<void> post_at(time_point when, priority prio, Fn&& fn, Args&&... args) {
        static_assert(std::is_void_v<exec::task_raw_return_t<Fn, Args...>>,
                      "worker_pool::post_at requires a callable returning void");
        MTHREAD_REQUIRE(shared_ != nullptr);
        if (!exec::is_pool_open(*shared_)) {
            return fail(exec::pool_closed_error(*shared_));
        }
        const auto now = clock::now();
        if (when <= now) {
            return post(prio, std::forward<Fn>(fn), std::forward<Args>(args)...);
        }

        auto t_shared = std::make_shared<exec::task_shared<void>>();
        t_shared->state = task_state::pending;

        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);

        fn::unique_fn<bool() noexcept> run_once{
            [t_shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                exec::execute_task_body<void>(t_shared, f, a);
                return false;
            }};

        return exec::enqueue_scheduled(shared_, when, now, t_shared, std::move(run_once));
    }

    // Runs a structured scope on this pool's workers. Returns `errc::misuse` if called from one of
    // this pool's own worker threads (check `in_worker()`). Caution: blocking inside a scope on
    // work dispatched to another pool can still deadlock if the pools wait on each other.
    template <typename Fn>
        requires std::invocable<Fn&, task_scope&>
    result<void> scope(Fn&& fn) {
        MTHREAD_REQUIRE(shared_ != nullptr);
        if (auto can = exec::can_start_pool_scope(*shared_); !can) {
            return fail(can.error());
        }
        task_scope s{exec::make_scope_state(shared_)};
        exec::scope_cleanup_guard guard{s.state_};
        std::invoke(fn, s);
        guard.committed = true;
        return exec::scope_join_and_finish(*s.state_, false);
    }

    // Gracefully drains queued non-repeating work and joins workers. Returns `errc::misuse` if
    // called from one of this pool's own worker threads.
    [[nodiscard]] inline result<void> close() noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return exec::shutdown_pool(*shared_, exec::shutdown_mode::graceful_close);
    }

    // Cancels all queued/repeating work and joins workers on external threads. When called from
    // one of this pool's own worker threads, requests stop non-blockingly and returns `ok()`.
    // No trailing `close()` call is needed after `stop()`.
    [[nodiscard]] inline result<void> stop() noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return exec::shutdown_pool(*shared_, exec::shutdown_mode::immediate_stop);
    }

    [[nodiscard]] inline bool in_worker() const noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return exec::is_in_pool_worker(*shared_);
    }

    [[nodiscard]] inline std::size_t threads() const noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return exec::pool_thread_count(*shared_);
    }

    [[nodiscard]] inline pool_state state() const noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return exec::pool_snapshot_state(*shared_);
    }

private:
    std::shared_ptr<exec::pool_shared> shared_;
};

} // namespace mthread
