module;
#include <mthread/macros.hpp>

export module mthread.exec:task;

import std;
import mthread.core;
import mthread.fn;
import mthread.wait;
import mthread.os;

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
template <typename T> class task_completer;
template <typename R> class scoped_task;
class task_scope;
class worker_pool;

// Intrusive zero-allocation completion waiter node for awaiter/coroutine frames.
// Must remain alive and belong to at most one task until unregistered or fired.
struct task_waiter {
    using callback_t = void (*)(task_waiter*) noexcept;

    callback_t on_done{nullptr};
    void* ctx{nullptr};
    task_waiter* prev{nullptr};
    task_waiter* next{nullptr};
    bool registered{false};

    inline task_waiter() noexcept = default;
    task_waiter(const task_waiter&) = delete;
    task_waiter& operator=(const task_waiter&) = delete;
    task_waiter(task_waiter&&) = delete;
    task_waiter& operator=(task_waiter&&) = delete;
};

} // namespace mthread

namespace mthread::exec {

struct scope_state;

template <typename T> struct is_result : std::false_type {};

template <typename T> struct is_result<result<T>> : std::true_type {};

template <typename T> inline constexpr bool is_result_v = is_result<std::remove_cv_t<T>>::value;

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

template <typename Fn, typename... Args> struct invoke_repeating_return {
    static constexpr bool takes_stop =
        std::invocable<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...>;
    using raw_invoke = std::conditional_t<
        takes_stop, std::invoke_result<std::decay_t<Fn>&, stop_token, std::decay_t<Args>&...>,
        std::invoke_result<std::decay_t<Fn>&, std::decay_t<Args>&...>>;
    using raw_type = typename raw_invoke::type;
};

template <typename Fn, typename... Args>
using repeating_raw_return_t = typename invoke_repeating_return<Fn, Args...>::raw_type;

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
    os::os_thread owned_thread{};
    std::weak_ptr<scope_state> scope_ref{};
    task_waiter* waiter_head{nullptr};
    task_waiter* waiter_tail{nullptr};
    task_waiter* running_waiter{nullptr};
    std::thread::id waiter_runner_thread{};
    bool is_repeating{false};
    bool value_consumed{false};
    bool detach_on_release{false};
    error err{};

    task_shared_base() = default;
    MTHREAD_EXEC_API ~task_shared_base();

    task_shared_base(const task_shared_base&) = delete;
    task_shared_base& operator=(const task_shared_base&) = delete;
    task_shared_base(task_shared_base&&) = delete;
    task_shared_base& operator=(task_shared_base&&) = delete;

    [[nodiscard]] MTHREAD_EXEC_API task_state snapshot_state() noexcept;
    [[nodiscard]] MTHREAD_EXEC_API bool begin_from_pending() noexcept;
    [[nodiscard]] MTHREAD_EXEC_API bool register_done_waiter(task_waiter& node) noexcept;
    MTHREAD_EXEC_API void unregister_done_waiter(task_waiter& node) noexcept;
    MTHREAD_EXEC_API void notify_done_waiters() noexcept;
    MTHREAD_EXEC_API void request_stop() noexcept;
    MTHREAD_EXEC_API void stop_and_wait_on_release() noexcept;
    MTHREAD_EXEC_API void release_nonblocking() noexcept;
    MTHREAD_EXEC_API void finish_void() noexcept;
    MTHREAD_EXEC_API void finish_error(error e) noexcept;
    MTHREAD_EXEC_API void finish_value_notify() noexcept;
};

template <typename T> struct task_shared final : task_shared_base {
    std::optional<T> value{};
};

template <> struct task_shared<void> final : task_shared_base {};

template <typename T>
[[nodiscard]] result<T> consume_final_task_locked(const std::shared_ptr<task_shared<T>>& s) {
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
        T out = std::move(*s->value);
        s->value.reset();
        return ok(std::move(out));
    }
}

template <typename T>
[[nodiscard]] result<T> try_consume_task(const std::shared_ptr<task_shared<T>>& s) {
    MTHREAD_REQUIRE(s != nullptr);
    std::unique_lock lk(s->mtx);
    if (!is_final(s->state)) {
        return fail(errc::would_block);
    }
    return consume_final_task_locked(s);
}

template <typename T>
[[nodiscard]] result<T> wait_and_consume_task(const std::shared_ptr<task_shared<T>>& s, deadline d,
                                              const stop_token& st) {
    MTHREAD_REQUIRE(s != nullptr);
    auto hook = wait::make_wakeup_hook(st, s->mtx, s->cv);
    {
        std::unique_lock lk(s->mtx);
        if (s->running_thread == std::this_thread::get_id()) {
            return fail(errc::misuse);
        }
        auto waited = wait::wait_until(lk, s->cv, d, st, [&] { return is_final(s->state); });
        if (!waited) {
            return fail(waited.error());
        }
        return consume_final_task_locked(s);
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
                if constexpr (is_result_v<raw_ret>) {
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
                if constexpr (is_result_v<raw_ret>) {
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
                bool transitioned = false;
                {
                    std::scoped_lock lk(shared->mtx);
                    if (!is_final(shared->state)) {
                        shared->value.emplace(std::move(*out_value));
                        shared->state = task_state::completed;
                        shared->running_thread = {};
                        transitioned = true;
                    }
                }
                if (transitioned) {
                    shared->finish_value_notify();
                }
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

} // namespace mthread::exec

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
        return exec::wait_and_consume_task(shared_, d, st);
    }

    // Non-blocking consume: returns errc::would_block while not final; otherwise consumes once.
    [[nodiscard]] inline result<T> try_get() {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return exec::try_consume_task(shared_);
    }

    // Returns false without invoking node.on_done if this task is already in a final state.
    [[nodiscard]] inline bool register_waiter(task_waiter& node) noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return shared_->register_done_waiter(node);
    }

    inline void unregister_waiter(task_waiter& node) noexcept {
        if (shared_) {
            shared_->unregister_done_waiter(node);
        }
    }

    // Non-blocking stop + detach for coroutine awaiters destroyed before task completion.
    inline void cancel_and_detach() noexcept {
        if (shared_) {
            auto s = std::move(shared_);
            s->release_nonblocking();
        }
    }

    // Constructs an already-failed task (useful for policy layers and short-circuit paths).
    [[nodiscard]] static inline task<T> failed(error err) {
        MTHREAD_REQUIRE(err.is_error());
        auto t_shared = std::make_shared<exec::task_shared<T>>();
        t_shared->finish_error(err);
        return task<T>{std::move(t_shared)};
    }

private:
    friend class worker_pool;
    friend class task_completer<T>;

    template <typename U> friend std::pair<task<U>, task_completer<U>> make_task_pair();

    template <typename Fn, typename... Args>
        requires exec::task_invocable<Fn, Args...> &&
                 (std::is_void_v<exec::task_value_t<Fn, Args...>> ||
                  std::move_constructible<exec::task_value_t<Fn, Args...>>)
    friend auto spawn(Fn&& fn, Args&&... args);

    explicit inline task(std::shared_ptr<exec::task_shared<T>> shared) noexcept
        : shared_(std::move(shared)) {}

    std::shared_ptr<exec::task_shared<T>> shared_;
};

// Move-only non-virtual async completion bridge producing a public task<T>.
// Double-call rule: FIRST CALL WINS; subsequent set_* calls are no-ops.
// Dropping an unfulfilled task_completer<T> completes the task with errc::cancelled so awaiters
// never hang. Tasks created via make_task_pair() detach on handle drop (non-blocking cancel).
template <typename T = void> class task_completer {
public:
    inline task_completer() noexcept = default;

    inline ~task_completer() noexcept {
        if (shared_) {
            shared_->finish_error(errc::cancelled);
        }
    }

    task_completer(const task_completer&) = delete;
    task_completer& operator=(const task_completer&) = delete;

    inline task_completer(task_completer&&) noexcept = default;

    inline task_completer& operator=(task_completer&& other) noexcept {
        if (this != &other) {
            if (shared_) {
                shared_->finish_error(errc::cancelled);
            }
            shared_ = std::move(other.shared_);
        }
        return *this;
    }

    [[nodiscard]] inline bool valid() const noexcept { return shared_ != nullptr; }

    [[nodiscard]] inline stop_token token() const noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return shared_->stop_src.token();
    }

    // Transitions pending -> running; returns false if the paired task was cancelled while pending.
    [[nodiscard]] inline bool begin() noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return shared_->begin_from_pending();
    }

    inline void set_error(error err) noexcept {
        if (!shared_) {
            return;
        }
        MTHREAD_REQUIRE(err.is_error());
        auto s = std::move(shared_);
        s->finish_error(err);
    }

    inline void set_value() noexcept
        requires std::is_void_v<T>
    {
        if (!shared_) {
            return;
        }
        auto s = std::move(shared_);
        s->finish_void();
    }

    template <typename U = T>
        requires(!std::is_void_v<T>) && std::constructible_from<T, U&&>
    inline void set_value(U&& value) noexcept {
        if (!shared_) {
            return;
        }
        auto s = std::move(shared_);
        bool notify = false;
        {
            std::scoped_lock lk(s->mtx);
            if (!is_final(s->state)) {
                s->value.emplace(std::forward<U>(value));
                s->state = task_state::completed;
                s->running_thread = {};
                notify = true;
            }
        }
        if (notify) {
            s->finish_value_notify();
        }
    }

    inline void set_result(result<T> res) noexcept {
        if (!res) {
            set_error(res.error());
            return;
        }
        if constexpr (std::is_void_v<T>) {
            set_value();
        } else {
            set_value(std::move(*res));
        }
    }

private:
    template <typename U> friend std::pair<task<U>, task_completer<U>> make_task_pair();

    explicit inline task_completer(std::shared_ptr<exec::task_shared<T>> shared) noexcept
        : shared_(std::move(shared)) {}

    std::shared_ptr<exec::task_shared<T>> shared_;
};

template <typename T = void>
[[nodiscard]] inline std::pair<task<T>, task_completer<T>> make_task_pair() {
    auto shared = std::make_shared<exec::task_shared<T>>();
    shared->state = task_state::pending;
    shared->detach_on_release = true;
    return {task<T>{shared}, task_completer<T>{std::move(shared)}};
}

// Starts `fn(args...)` (or `fn(stop_token, args...)` if `fn` accepts a `stop_token`)
// on its own dedicated thread.
template <typename Fn, typename... Args>
    requires exec::task_invocable<Fn, Args...> &&
             (std::is_void_v<exec::task_value_t<Fn, Args...>> ||
              std::move_constructible<exec::task_value_t<Fn, Args...>>)
[[nodiscard]] auto spawn(Fn&& fn, Args&&... args) {
    static_assert(!std::is_reference_v<exec::task_raw_return_t<Fn, Args...>>,
                  "mthread::spawn callable cannot return a reference; return by value");
    using R = exec::task_value_t<Fn, Args...>;
    auto shared = std::make_shared<exec::task_shared<R>>();
    shared->state = task_state::pending;

    auto bound_fn = std::decay_t<Fn>(std::forward<Fn>(fn));
    auto bound_args = std::make_tuple(std::forward<Args>(args)...);

    fn::unique_fn<void() noexcept> entry{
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
            exec::execute_task_body<R>(shared, f, a);
        }};

    if (!shared->owned_thread.start(std::move(entry))) {
        shared->finish_error(errc::resource_exhausted);
        return task<R>{std::move(shared)};
    }

    return task<R>{std::move(shared)};
}

} // namespace mthread
