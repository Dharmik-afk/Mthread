module;
#include <mthread/macros.hpp>

export module mthread.exec:task;

import std;
import mthread.core;

export namespace mthread {

enum class task_state : std::uint8_t {
    pending,
    running,
    completed,
    cancelled,
    failed,
};

[[nodiscard]] constexpr inline bool is_final(task_state s) noexcept {
    return s == task_state::completed || s == task_state::cancelled || s == task_state::failed;
}

template <typename T> class task;
template <typename R> class scoped_task;
class task_scope;
class worker_pool;

} // namespace mthread

export namespace mthread::exec::detail {

struct scope_state;

MTHREAD_EXEC_API void record_scope_error(scope_state& scope, error err) noexcept;
MTHREAD_EXEC_API void set_spawn_failure_countdown_for_test(int successes_before_failure) noexcept;

class os_thread {
public:
    inline os_thread() noexcept = default;
    MTHREAD_EXEC_API ~os_thread();

    os_thread(const os_thread&) = delete;
    os_thread& operator=(const os_thread&) = delete;

    inline os_thread(os_thread&& other) noexcept : impl_(std::exchange(other.impl_, nullptr)) {}

    inline os_thread& operator=(os_thread&& other) noexcept {
        if (this != &other) {
            reset();
            impl_ = std::exchange(other.impl_, nullptr);
        }
        return *this;
    }

    [[nodiscard]] inline bool joinable() const noexcept { return impl_ != nullptr; }
    [[nodiscard]] MTHREAD_EXEC_API bool is_current_thread() const noexcept;
    [[nodiscard]] MTHREAD_EXEC_API bool start(core::detail::unique_fn<void() noexcept> fn) noexcept;
    MTHREAD_EXEC_API void join() noexcept;
    MTHREAD_EXEC_API void detach() noexcept;
    MTHREAD_EXEC_API void reset() noexcept;

private:
    struct impl;
    impl* impl_{nullptr};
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
concept task_invocable = std::constructible_from<std::decay_t<Fn>, Fn> &&
                         (std::constructible_from<std::decay_t<Args>, Args> && ...) &&
                         (std::invocable<std::decay_t<Fn>, stop_token, std::decay_t<Args>...> ||
                          std::invocable<std::decay_t<Fn>, std::decay_t<Args>...>);

template <typename Fn, typename... Args>
concept repeating_invocable =
    std::constructible_from<std::decay_t<Fn>, Fn> &&
    (std::constructible_from<std::decay_t<Args>, Args> && ...) &&
    (std::invocable<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...> ||
     std::invocable<std::decay_t<Fn>&, std::decay_t<Args>&...>);

template <typename Fn, typename... Args> struct invoke_task_return {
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

template <typename Fn, typename... Args>
using task_raw_return_t = typename invoke_task_return<Fn, Args...>::raw_type;

template <typename Fn, typename... Args>
using task_value_t = typename invoke_task_return<Fn, Args...>::value_type;

// Non-polymorphic base keeps std::shared_ptr<task_shared<T>> -> task_shared_base
// free of virtual tables and RTTI across `-fno-rtti` library/consumer boundaries.
struct task_shared_base {
    std::mutex mtx;
    std::condition_variable cv;
    task_state state{task_state::pending};
    stop_source stop_src{};
    std::thread::id running_thread{};
    os_thread owned_thread{};
    std::weak_ptr<scope_state> scope_ref{};
    bool is_repeating{false};
    bool value_consumed{false};
    error err{};

    task_shared_base() = default;
    MTHREAD_EXEC_API ~task_shared_base();

    task_shared_base(const task_shared_base&) = delete;
    task_shared_base& operator=(const task_shared_base&) = delete;
    task_shared_base(task_shared_base&&) = delete;
    task_shared_base& operator=(task_shared_base&&) = delete;

    [[nodiscard]] MTHREAD_EXEC_API task_state snapshot_state() noexcept;
    MTHREAD_EXEC_API void request_stop() noexcept;
    MTHREAD_EXEC_API void stop_and_wait_on_release() noexcept;
    MTHREAD_EXEC_API void finish_void() noexcept;
    MTHREAD_EXEC_API void finish_error(error e) noexcept;
};

template <typename T> struct task_shared final : task_shared_base {
    std::optional<T> value{};
};

template <> struct task_shared<void> final : task_shared_base {};

template <typename T>
[[nodiscard]] result<T> wait_and_consume_task(const std::shared_ptr<task_shared<T>>& s, deadline d,
                                              const stop_token& st) {
    MTHREAD_REQUIRE(s != nullptr);
    auto hook = core::detail::make_wakeup_hook(st, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        if (s->running_thread == std::this_thread::get_id()) {
            return fail(errc::misuse);
        }
        auto waited =
            core::detail::wait_until(lk, s->cv, d, st, [&] { return is_final(s->state); });
        if (!waited) {
            return fail(waited.error());
        }
        if (s->value_consumed) {
            return fail(errc::misuse);
        }
        s->value_consumed = true;
        if (s->state == task_state::cancelled) {
            return fail(errc::cancelled);
        }
        if (s->state == task_state::failed) {
            return fail(s->err);
        }
        if constexpr (std::is_void_v<T>) {
            return ok();
        } else {
            if (!s->value.has_value()) {
                return fail(errc::misuse);
            }
            return ok(std::move(*s->value));
        }
    }
}

// NOLINTBEGIN(bugprone-exception-escape) -- body is enclosed in try/catch
template <typename T, typename Fn, typename... Args>
void execute_task_body(const std::shared_ptr<task_shared<T>>& shared, Fn& fn,
                       std::tuple<Args...>& args) noexcept {
    auto invoke_local = [&](auto& local_fn, auto& local_args) {
        if constexpr (std::invocable<Fn, stop_token, Args...>) {
            return std::apply(
                [&](auto&... a) {
                    return std::invoke(std::move(local_fn), shared->stop_src.token(),
                                       std::move(a)...);
                },
                local_args);
        } else {
            return std::apply(
                [&](auto&... a) { return std::invoke(std::move(local_fn), std::move(a)...); },
                local_args);
        }
    };

#if !MTHREAD_NO_EXCEPTIONS
    try {
#endif
        if constexpr (std::is_void_v<T>) {
            std::optional<error> failure;
            {
                auto local_fn = std::move(fn);
                auto local_args = std::move(args);
                using raw_ret = decltype(invoke_local(local_fn, local_args));
                if constexpr (is_result<raw_ret>::value) {
                    auto res = invoke_local(local_fn, local_args);
                    if (!res) {
                        failure = res.error();
                    }
                } else {
                    invoke_local(local_fn, local_args);
                }
            }
            if (failure) {
                shared->finish_error(*failure);
            } else {
                shared->finish_void();
            }
        } else {
            std::optional<T> out_value;
            std::optional<error> failure;
            {
                auto local_fn = std::move(fn);
                auto local_args = std::move(args);
                using raw_ret = decltype(invoke_local(local_fn, local_args));
                if constexpr (is_result<raw_ret>::value) {
                    auto res = invoke_local(local_fn, local_args);
                    if (!res) {
                        failure = res.error();
                    } else {
                        out_value.emplace(std::move(*res));
                    }
                } else {
                    out_value.emplace(invoke_local(local_fn, local_args));
                }
            }
            if (failure) {
                shared->finish_error(*failure);
            } else {
                {
                    std::scoped_lock lk(shared->mtx);
                    shared->value.emplace(std::move(*out_value));
                    shared->state = task_state::completed;
                    shared->running_thread = {};
                }
                shared->cv.notify_all();
            }
        }
#if !MTHREAD_NO_EXCEPTIONS
    } catch (const error_exception& ex) {
        shared->finish_error(ex.value());
    } catch (...) {
        shared->finish_error(error_from_current_exception());
    }
#endif
}

template <typename Fn, typename... Args>
[[nodiscard]] bool execute_repeating_tick(const std::shared_ptr<task_shared<void>>& shared, Fn& fn,
                                          std::tuple<Args...>& args) noexcept {
    auto invoke_fn = [&]() {
        if constexpr (std::invocable<Fn&, stop_token, Args&...>) {
            return std::apply(
                [&](auto&... a) { return std::invoke(fn, shared->stop_src.token(), a...); }, args);
        } else {
            return std::apply([&](auto&... a) { return std::invoke(fn, a...); }, args);
        }
    };

#if !MTHREAD_NO_EXCEPTIONS
    try {
#endif
        using raw_ret = decltype(invoke_fn());
        if constexpr (is_result<raw_ret>::value) {
            auto res = invoke_fn();
            if (!res) {
                shared->finish_error(res.error());
                return false;
            }
            return true;
        } else {
            invoke_fn();
            return true;
        }
#if !MTHREAD_NO_EXCEPTIONS
    } catch (const error_exception& ex) {
        shared->finish_error(ex.value());
        return false;
    } catch (...) {
        shared->finish_error(error_from_current_exception());
        return false;
    }
#endif
}
// NOLINTEND(bugprone-exception-escape)

} // namespace mthread::exec::detail

export namespace mthread {

template <typename T = void> class [[nodiscard]] task {
public:
    inline ~task() noexcept {
        if (shared_) {
            shared_->stop_and_wait_on_release();
        }
    }

    task(const task&) = delete;
    task& operator=(const task&) = delete;

    inline task(task&&) noexcept = default;

    inline task& operator=(task&& other) noexcept {
        if (this != &other) {
            if (shared_) {
                shared_->stop_and_wait_on_release();
            }
            shared_ = std::move(other.shared_);
        }
        return *this;
    }

    [[nodiscard]] inline task_state state() const noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return shared_->snapshot_state();
    }

    [[nodiscard]] inline bool done() const noexcept { return is_final(state()); }

    inline void cancel() noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        shared_->request_stop();
    }

    [[nodiscard]] inline result<T> get(const stop_token& st = {}) {
        return get_in(deadline::never(), st);
    }

    [[nodiscard]] inline result<T> get_in(deadline d, const stop_token& st = {}) {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return exec::detail::wait_and_consume_task(shared_, d, st);
    }

private:
    friend class worker_pool;

    template <typename Fn, typename... Args>
        requires exec::detail::task_invocable<Fn, Args...> &&
                 (std::is_void_v<exec::detail::task_value_t<Fn, Args...>> ||
                  std::move_constructible<exec::detail::task_value_t<Fn, Args...>>)
    friend auto run(Fn&& fn, Args&&... args);

    explicit inline task(std::shared_ptr<exec::detail::task_shared<T>> shared) noexcept
        : shared_(std::move(shared)) {}

    std::shared_ptr<exec::detail::task_shared<T>> shared_;
};

// Starts `fn(args...)` (or `fn(stop_token, args...)` if `fn` accepts a `stop_token`)
// on its own dedicated thread.
template <typename Fn, typename... Args>
    requires exec::detail::task_invocable<Fn, Args...> &&
             (std::is_void_v<exec::detail::task_value_t<Fn, Args...>> ||
              std::move_constructible<exec::detail::task_value_t<Fn, Args...>>)
[[nodiscard]] auto run(Fn&& fn, Args&&... args) {
    static_assert(!std::is_reference_v<exec::detail::task_raw_return_t<Fn, Args...>>,
                  "mthread::run callable cannot return a reference; return by value");
    using R = exec::detail::task_value_t<Fn, Args...>;
    auto shared = std::make_shared<exec::detail::task_shared<R>>();
    shared->state = task_state::pending;

    auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
    auto bound_args = std::make_tuple(std::forward<Args>(args)...);

    core::detail::unique_fn<void() noexcept> entry{
        [shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
            {
                std::scoped_lock lk(shared->mtx);
                if (shared->state == task_state::cancelled || shared->stop_src.stop_requested()) {
                    shared->state = task_state::cancelled;
                    shared->err = errc::cancelled;
                    shared->cv.notify_all();
                    return;
                }
                shared->state = task_state::running;
                shared->running_thread = std::this_thread::get_id();
            }
            exec::detail::execute_task_body<R>(shared, f, a);
        }};

    if (!shared->owned_thread.start(std::move(entry))) {
        shared->finish_error(errc::resource_exhausted);
        return task<R>{std::move(shared)};
    }

    return task<R>{std::move(shared)};
}

} // namespace mthread
