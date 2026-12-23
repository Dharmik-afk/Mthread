module;
#include <mthread/macros.hpp>

export module mthread.exec:worker_pool;

import std;
import mthread.core;
import :task;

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

} // namespace mthread

export namespace mthread::exec::detail {

struct pool_shared;
struct pool_lifetime;

[[nodiscard]] MTHREAD_EXEC_API bool is_pool_open(const pool_shared& pool) noexcept;

[[nodiscard]] MTHREAD_EXEC_API result<void>
enqueue_ready(const std::shared_ptr<pool_shared>& pool, priority prio, time_point enqueued_at,
              std::shared_ptr<task_shared_base> task_shared,
              std::shared_ptr<task_handle_lifetime> pool_handle,
              core::detail::unique_fn<bool() noexcept> run_once);

[[nodiscard]] MTHREAD_EXEC_API result<void>
enqueue_scheduled(const std::shared_ptr<pool_shared>& pool, time_point run_at,
                  time_point enqueued_at, std::shared_ptr<task_shared_base> task_shared,
                  std::shared_ptr<task_handle_lifetime> pool_handle,
                  core::detail::unique_fn<bool() noexcept> run_once);

[[nodiscard]] MTHREAD_EXEC_API result<void>
enqueue_repeating(const std::shared_ptr<pool_shared>& pool, duration interval,
                  time_point enqueued_at, std::shared_ptr<task_shared_base> task_shared,
                  std::shared_ptr<task_handle_lifetime> pool_handle,
                  core::detail::unique_fn<bool() noexcept> run_once);

} // namespace mthread::exec::detail

export namespace mthread {

class worker_pool {
public:
    inline worker_pool() noexcept = default;

    [[nodiscard]] MTHREAD_EXEC_API pool_state state() const noexcept;

    template <typename Fn, typename... Args>
        requires(!std::same_as<std::remove_cvref_t<Fn>, priority>) &&
                exec::detail::task_invocable<Fn, Args...> &&
                (std::is_void_v<exec::detail::task_value_t<Fn, Args...>> ||
                 std::move_constructible<exec::detail::task_value_t<Fn, Args...>>)
    [[nodiscard]] auto run(Fn&& fn, Args&&... args) const {
        return run(priority::normal, std::forward<Fn>(fn), std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires exec::detail::task_invocable<Fn, Args...> &&
                 (std::is_void_v<exec::detail::task_value_t<Fn, Args...>> ||
                  std::move_constructible<exec::detail::task_value_t<Fn, Args...>>)
    [[nodiscard]] auto run(priority prio, Fn&& fn, Args&&... args) const
        -> result<task<exec::detail::task_value_t<Fn, Args...>>> {
        using R = exec::detail::task_value_t<Fn, Args...>;
        if (!shared_ || !exec::detail::is_pool_open(*shared_)) {
            return fail(errc::closed);
        }

        auto t_shared = std::make_shared<exec::detail::task_shared<R>>();
        t_shared->state = task_state::queued;
        auto lifetime = std::make_shared<exec::detail::task_handle_lifetime>(t_shared);

        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);

        core::detail::unique_fn<bool() noexcept> run_once{
            [t_shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                exec::detail::execute_task_body<R>(t_shared, f, a);
                return false;
            }};

        auto res = exec::detail::enqueue_ready(shared_, prio, clock::now(), t_shared, lifetime,
                                               std::move(run_once));
        if (!res) {
            return fail(res.error());
        }
        return ok(task<R>{std::move(t_shared), std::move(lifetime)});
    }

    template <typename Rep, typename Period, typename Fn, typename... Args>
        requires exec::detail::task_invocable<Fn, Args...> &&
                 (std::is_void_v<exec::detail::task_value_t<Fn, Args...>> ||
                  std::move_constructible<exec::detail::task_value_t<Fn, Args...>>)
    [[nodiscard]] auto run_after(std::chrono::duration<Rep, Period> delay, Fn&& fn,
                                 Args&&... args) const {
        const auto now = clock::now();
        if (delay <= std::chrono::duration<Rep, Period>::zero()) {
            return run(priority::normal, std::forward<Fn>(fn), std::forward<Args>(args)...);
        }
        constexpr auto max_ns = duration::max();
        const auto max_in_rep =
            std::chrono::duration_cast<std::chrono::duration<Rep, Period>>(max_ns);
        const auto dur =
            (delay >= max_in_rep) ? max_ns : std::chrono::duration_cast<duration>(delay);
        return run_at(core::detail::saturating_deadline(now, dur), std::forward<Fn>(fn),
                      std::forward<Args>(args)...);
    }

    template <typename Fn, typename... Args>
        requires exec::detail::task_invocable<Fn, Args...> &&
                 (std::is_void_v<exec::detail::task_value_t<Fn, Args...>> ||
                  std::move_constructible<exec::detail::task_value_t<Fn, Args...>>)
    [[nodiscard]] auto run_at(time_point when, Fn&& fn, Args&&... args) const
        -> result<task<exec::detail::task_value_t<Fn, Args...>>> {
        using R = exec::detail::task_value_t<Fn, Args...>;
        if (!shared_ || !exec::detail::is_pool_open(*shared_)) {
            return fail(errc::closed);
        }
        const auto now = clock::now();
        if (when <= now) {
            return run(priority::normal, std::forward<Fn>(fn), std::forward<Args>(args)...);
        }

        auto t_shared = std::make_shared<exec::detail::task_shared<R>>();
        t_shared->state = task_state::scheduled;
        auto lifetime = std::make_shared<exec::detail::task_handle_lifetime>(t_shared);

        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);

        core::detail::unique_fn<bool() noexcept> run_once{
            [t_shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                exec::detail::execute_task_body<R>(t_shared, f, a);
                return false;
            }};

        auto res = exec::detail::enqueue_scheduled(shared_, when, now, t_shared, lifetime,
                                                   std::move(run_once));
        if (!res) {
            return fail(res.error());
        }
        return ok(task<R>{std::move(t_shared), std::move(lifetime)});
    }

    template <typename Rep, typename Period, typename Fn, typename... Args>
        requires exec::detail::repeating_invocable<Fn, Args...>
    [[nodiscard]] result<task<void>> run_every(std::chrono::duration<Rep, Period> interval, Fn&& fn,
                                               Args&&... args) const {
        if (!shared_ || !exec::detail::is_pool_open(*shared_)) {
            return fail(errc::closed);
        }
        if (interval < std::chrono::duration<Rep, Period>::zero()) {
            return fail(errc::invalid_argument);
        }
        constexpr auto max_ns = duration::max();
        const auto max_in_rep =
            std::chrono::duration_cast<std::chrono::duration<Rep, Period>>(max_ns);
        const auto dur =
            (interval >= max_in_rep) ? max_ns : std::chrono::duration_cast<duration>(interval);

        auto t_shared = std::make_shared<exec::detail::task_shared<void>>();
        t_shared->state = task_state::queued;
        t_shared->is_repeating = true;
        auto lifetime = std::make_shared<exec::detail::task_handle_lifetime>(t_shared);

        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);

        core::detail::unique_fn<bool() noexcept> run_once{
            [t_shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                return exec::detail::execute_repeating_tick(t_shared, f, a);
            }};

        auto res = exec::detail::enqueue_repeating(shared_, dur, clock::now(), t_shared, lifetime,
                                                   std::move(run_once));
        if (!res) {
            return fail(res.error());
        }
        return ok(task<void>{std::move(t_shared), std::move(lifetime)});
    }

    [[nodiscard]] MTHREAD_EXEC_API result<void> close() const;
    [[nodiscard]] MTHREAD_EXEC_API result<void> stop() const;

private:
    friend MTHREAD_EXEC_API result<worker_pool> workers(std::size_t count);

    inline worker_pool(std::shared_ptr<exec::detail::pool_shared> shared,
                       std::shared_ptr<exec::detail::pool_lifetime> lifetime) noexcept
        : shared_(std::move(shared)), lifetime_(std::move(lifetime)) {}

    std::shared_ptr<exec::detail::pool_shared> shared_;
    std::shared_ptr<exec::detail::pool_lifetime> lifetime_;
};

[[nodiscard]] MTHREAD_EXEC_API result<worker_pool> workers(std::size_t count);

} // namespace mthread
