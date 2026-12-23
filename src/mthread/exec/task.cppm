module;
#include <mthread/macros.hpp>

export module mthread.exec:task;

import std;
import mthread.core;

export namespace mthread {

enum class task_state : std::uint8_t {
    scheduled,
    queued,
    running,
    done,
    failed,
    cancelled,
};

[[nodiscard]] constexpr inline bool is_final(task_state s) noexcept {
    return s == task_state::done || s == task_state::failed || s == task_state::cancelled;
}

template <typename T> class task;
class worker_pool;

} // namespace mthread

export namespace mthread::exec::detail {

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

    using raw_type =
        std::conditional_t<takes_stop,
                           std::invoke_result<std::decay_t<Fn>, stop_token, std::decay_t<Args>...>,
                           std::invoke_result<std::decay_t<Fn>, std::decay_t<Args>...>>;

    using value_type = typename unwrap_result<typename raw_type::type>::type;
};

template <typename Fn, typename... Args>
using task_value_t = typename invoke_task_return<Fn, Args...>::value_type;

// Non-polymorphic base keeps std::shared_ptr<task_shared<T>> -> task_shared_base
// free of virtual tables and RTTI across `-fno-rtti` library/consumer boundaries.
struct task_shared_base {
    std::mutex mtx;
    std::condition_variable cv;
    task_state state{task_state::queued};
    stop_source stop_src{};
    std::thread::id running_thread{};
    std::thread owned_thread{};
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

struct task_handle_lifetime {
    std::shared_ptr<task_shared_base> shared;

    explicit inline task_handle_lifetime(std::shared_ptr<task_shared_base> s) noexcept
        : shared(std::move(s)) {}

    inline ~task_handle_lifetime() noexcept {
        if (shared) {
            shared->stop_and_wait_on_release();
        }
    }

    task_handle_lifetime(const task_handle_lifetime&) = delete;
    task_handle_lifetime& operator=(const task_handle_lifetime&) = delete;
    task_handle_lifetime(task_handle_lifetime&&) = delete;
    task_handle_lifetime& operator=(task_handle_lifetime&&) = delete;
};

// NOLINTBEGIN(bugprone-exception-escape) -- body is enclosed in try/catch
template <typename T, typename Fn, typename... Args>
void execute_task_body(const std::shared_ptr<task_shared<T>>& shared, Fn& fn,
                       std::tuple<Args...>& args) noexcept {
    auto invoke_fn = [&]() {
        if constexpr (std::invocable<Fn, stop_token, Args...>) {
            return std::apply(
                [&](auto&... a) {
                    return std::invoke(std::move(fn), shared->stop_src.token(), std::move(a)...);
                },
                args);
        } else {
            return std::apply(
                [&](auto&... a) { return std::invoke(std::move(fn), std::move(a)...); }, args);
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
                return;
            }
            if constexpr (!std::is_void_v<T>) {
                {
                    std::scoped_lock lk(shared->mtx);
                    shared->value.emplace(std::move(*res));
                    shared->state = task_state::done;
                    shared->running_thread = {};
                }
                shared->cv.notify_all();
            } else {
                shared->finish_void();
            }
        } else if constexpr (std::is_void_v<raw_ret>) {
            invoke_fn();
            shared->finish_void();
        } else {
            auto val = invoke_fn();
            {
                std::scoped_lock lk(shared->mtx);
                shared->value.emplace(std::move(val));
                shared->state = task_state::done;
                shared->running_thread = {};
            }
            shared->cv.notify_all();
        }
#if !MTHREAD_NO_EXCEPTIONS
    } catch (const error_exception& ex) {
        shared->finish_error(ex.value());
    } catch (...) {
        shared->finish_error(errc::misuse);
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
        shared->finish_error(errc::misuse);
        return false;
    }
#endif
}
// NOLINTEND(bugprone-exception-escape)

} // namespace mthread::exec::detail

export namespace mthread {

template <typename T = void> class [[nodiscard]] task {
public:
    inline task() noexcept = default;

    [[nodiscard]] result<T> wait(const wait_options& opts = {}) const {
        auto s = shared_;
        if (!s) {
            return fail(errc::misuse);
        }
        auto hook = core::detail::make_wakeup_hook(opts.stop, s->mtx, s->cv);
        {
            std::unique_lock lk(s->mtx);
            if (s->running_thread == std::this_thread::get_id()) {
                return fail(errc::misuse);
            }
            auto waited = core::detail::wait_with_options(lk, s->cv, opts,
                                                          [&] { return is_final(s->state); });
            if (!waited) {
                return fail(waited.error());
            }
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
                if constexpr (std::copy_constructible<T>) {
                    return ok(*s->value);
                } else {
                    if (s->value_consumed) {
                        return fail(errc::misuse);
                    }
                    s->value_consumed = true;
                    return ok(std::move(*s->value));
                }
            }
        }
    }

    inline void stop() const noexcept {
        if (shared_) {
            shared_->request_stop();
        }
    }

    [[nodiscard]] inline task_state state() const noexcept {
        return shared_ ? shared_->snapshot_state() : task_state::cancelled;
    }

private:
    friend class worker_pool;

    template <typename Fn, typename... Args>
        requires exec::detail::task_invocable<Fn, Args...> &&
                 (std::is_void_v<exec::detail::task_value_t<Fn, Args...>> ||
                  std::move_constructible<exec::detail::task_value_t<Fn, Args...>>)
    friend auto run(Fn&& fn, Args&&... args);

    inline task(std::shared_ptr<exec::detail::task_shared<T>> shared,
                std::shared_ptr<exec::detail::task_handle_lifetime> lifetime) noexcept
        : shared_(std::move(shared)), lifetime_(std::move(lifetime)) {}

    std::shared_ptr<exec::detail::task_shared<T>> shared_;
    std::shared_ptr<exec::detail::task_handle_lifetime> lifetime_;
};

// Starts `fn(args...)` (or `fn(stop_token, args...)` if `fn` accepts a `stop_token`)
// on its own dedicated thread.
template <typename Fn, typename... Args>
    requires exec::detail::task_invocable<Fn, Args...> &&
             (std::is_void_v<exec::detail::task_value_t<Fn, Args...>> ||
              std::move_constructible<exec::detail::task_value_t<Fn, Args...>>)
[[nodiscard]] auto run(Fn&& fn, Args&&... args) {
    using R = exec::detail::task_value_t<Fn, Args...>;
    auto shared = std::make_shared<exec::detail::task_shared<R>>();
    shared->state = task_state::running;

    auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
    auto bound_args = std::make_tuple(std::forward<Args>(args)...);

    auto entry = [shared, f = std::move(bound_fn), a = std::move(bound_args)]() mutable noexcept {
        {
            std::scoped_lock lk(shared->mtx);
            if (shared->state == task_state::cancelled || shared->stop_src.requested()) {
                shared->state = task_state::cancelled;
                shared->err = errc::cancelled;
                shared->cv.notify_all();
                return;
            }
            shared->running_thread = std::this_thread::get_id();
        }
        exec::detail::execute_task_body<R>(shared, f, a);
    };

#if !MTHREAD_NO_EXCEPTIONS
    try {
        shared->owned_thread = std::thread(std::move(entry));
    } catch (...) {
        shared->state = task_state::failed;
        shared->err = errc::misuse;
        return task<R>{std::move(shared), nullptr};
    }
#else
    shared->owned_thread = std::thread(std::move(entry));
#endif

    auto lifetime = std::make_shared<exec::detail::task_handle_lifetime>(shared);
    return task<R>{std::move(shared), std::move(lifetime)};
}

} // namespace mthread
