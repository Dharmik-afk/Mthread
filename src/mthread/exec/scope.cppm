module;
#include <mthread/macros.hpp>

export module mthread.exec:scope;

import std;
import mthread.core;
import :task;

export namespace mthread {

enum class priority : std::uint8_t;

} // namespace mthread

export namespace mthread::exec::detail {

struct pool_shared;

[[nodiscard]] MTHREAD_EXEC_API result<void>
enqueue_ready(const std::shared_ptr<pool_shared>& pool, priority prio, time_point enqueued_at,
              std::shared_ptr<task_shared_base> task_shared,
              core::detail::unique_fn<bool() noexcept> run_once);

[[nodiscard]] MTHREAD_EXEC_API std::shared_ptr<scope_state>
make_scope_state(std::shared_ptr<pool_shared> pool);

[[nodiscard]] MTHREAD_EXEC_API std::shared_ptr<pool_shared>
scope_pool(const scope_state& state) noexcept;

[[nodiscard]] MTHREAD_EXEC_API stop_token scope_token(const scope_state& state) noexcept;

[[nodiscard]] MTHREAD_EXEC_API bool
scope_register_task(scope_state& state, std::shared_ptr<task_shared_base> task_shared);

MTHREAD_EXEC_API void scope_cancel_all(scope_state& state) noexcept;

[[nodiscard]] MTHREAD_EXEC_API result<void> scope_join_and_finish(scope_state& state,
                                                                  bool cancel_first) noexcept;

struct scope_cleanup_guard {
    std::shared_ptr<scope_state> state;
    bool committed{false};

    explicit inline scope_cleanup_guard(std::shared_ptr<scope_state> s) noexcept
        : state(std::move(s)) {}

    inline ~scope_cleanup_guard() noexcept {
        if (!committed && state) {
            (void)scope_join_and_finish(*state, true);
        }
    }

    scope_cleanup_guard(const scope_cleanup_guard&) = delete;
    scope_cleanup_guard& operator=(const scope_cleanup_guard&) = delete;
    scope_cleanup_guard(scope_cleanup_guard&&) = delete;
    scope_cleanup_guard& operator=(scope_cleanup_guard&&) = delete;
};

} // namespace mthread::exec::detail

export namespace mthread {

template <typename R = void> class scoped_task {
public:
    [[nodiscard]] inline task_state state() const noexcept { return shared_->snapshot_state(); }

    [[nodiscard]] inline bool done() const noexcept { return is_final(state()); }

    inline void cancel() noexcept { shared_->request_stop(); }

    [[nodiscard]] inline result<R> get(const stop_token& st = {}) {
        return get_in(deadline::never(), st);
    }

    [[nodiscard]] inline result<R> get_in(deadline d, const stop_token& st = {}) {
        return exec::detail::wait_and_consume_task(shared_, d, st);
    }

private:
    friend class task_scope;

    explicit inline scoped_task(std::shared_ptr<exec::detail::task_shared<R>> shared) noexcept
        : shared_(std::move(shared)) {}

    std::shared_ptr<exec::detail::task_shared<R>> shared_;
};

class task_scope {
public:
    task_scope(const task_scope&) = delete;
    task_scope& operator=(const task_scope&) = delete;
    task_scope(task_scope&&) = delete;
    task_scope& operator=(task_scope&&) = delete;

    template <typename Fn, typename... Args>
        requires exec::detail::task_invocable<Fn, Args...> &&
                 (std::is_void_v<exec::detail::task_value_t<Fn, Args...>> ||
                  std::move_constructible<exec::detail::task_value_t<Fn, Args...>>)
    auto run(Fn&& fn, Args&&... args) -> scoped_task<exec::detail::task_value_t<Fn, Args...>> {
        static_assert(!std::is_reference_v<exec::detail::task_raw_return_t<Fn, Args...>>,
                      "task_scope::run callable cannot return a reference; return by value");
        using R = exec::detail::task_value_t<Fn, Args...>;
        auto t_shared = std::make_shared<exec::detail::task_shared<R>>();
        t_shared->state = task_state::pending;
        t_shared->scope_ref = state_;

        const bool already_cancelled = exec::detail::scope_register_task(*state_, t_shared);
        if (already_cancelled) {
            t_shared->request_stop();
            return scoped_task<R>{std::move(t_shared)};
        }

        auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
        auto bound_args = std::make_tuple(std::forward<Args>(args)...);

        if (auto pool = exec::detail::scope_pool(*state_)) {
            core::detail::unique_fn<bool() noexcept> run_once{
                [t_shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                    exec::detail::execute_task_body<R>(t_shared, f, a);
                    return false;
                }};
            auto res = exec::detail::enqueue_ready(pool, static_cast<priority>(1), clock::now(),
                                                   t_shared, std::move(run_once));
            if (!res) {
                t_shared->finish_error(res.error());
            }
        } else {
            core::detail::unique_fn<void() noexcept> entry{
                [t_shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
                    {
                        std::scoped_lock lk(t_shared->mtx);
                        if (t_shared->state == task_state::cancelled ||
                            t_shared->stop_src.stop_requested()) {
                            t_shared->state = task_state::cancelled;
                            t_shared->err = errc::cancelled;
                            t_shared->cv.notify_all();
                            return;
                        }
                        t_shared->state = task_state::running;
                        t_shared->running_thread = std::this_thread::get_id();
                    }
                    exec::detail::execute_task_body<R>(t_shared, f, a);
                }};
            if (!t_shared->owned_thread.start(std::move(entry))) {
                t_shared->finish_error(errc::resource_exhausted);
            }
        }

        return scoped_task<R>{std::move(t_shared)};
    }

    [[nodiscard]] inline stop_token token() const noexcept {
        return exec::detail::scope_token(*state_);
    }

    inline void cancel_all() noexcept { exec::detail::scope_cancel_all(*state_); }

private:
    friend class worker_pool;

    template <typename Fn>
        requires std::invocable<Fn&, task_scope&>
    friend result<void> scope(Fn&& fn);

    explicit inline task_scope(std::shared_ptr<exec::detail::scope_state> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<exec::detail::scope_state> state_;
};

template <typename Fn>
    requires std::invocable<Fn&, task_scope&>
inline result<void> scope(Fn&& fn) {
    task_scope s{exec::detail::make_scope_state(nullptr)};
    exec::detail::scope_cleanup_guard guard{s.state_};
    std::invoke(fn, s);
    guard.committed = true;
    return exec::detail::scope_join_and_finish(*s.state_, false);
}

} // namespace mthread
