module;
#include <mthread/macros.hpp>

export module mthread.coro:co_task;

import std;
import mthread.core;
import mthread.exec;

export namespace mthread {

inline constexpr std::size_t default_coop_budget = 64;

// Non-virtual, drop-safe scheduler adapter for coroutines (zero RTTI, zero virtuals).
// `fn(arg, dropped)` is invoked exactly once if `schedule`/`schedule_at` returns `ok()`:
//   - `dropped == false` when the scheduler executes the work item normally.
//   - `dropped == true` if the scheduler discards queued work during `stop()`.
// When `schedule`/`schedule_at` returns an error, `fn` is NOT invoked and the caller keeps
// ownership of `arg`.
struct coro_scheduler {
    using thunk_t = void (*)(void* arg, bool dropped) noexcept;

    void* ctx{nullptr};
    result<void> (*schedule)(void* ctx, priority prio, thunk_t fn, void* arg) noexcept {nullptr};
    result<void> (*schedule_at)(void* ctx, time_point when, priority prio, thunk_t fn,
                                void* arg) noexcept {nullptr};
    bool (*in_scheduler)(void* ctx) noexcept {nullptr};

    [[nodiscard]] inline bool valid() const noexcept { return schedule != nullptr; }

    [[nodiscard]] inline bool in_this_scheduler() const noexcept {
        return in_scheduler != nullptr && in_scheduler(ctx);
    }

    [[nodiscard]] inline result<void> post(priority prio, thunk_t fn, void* arg) const noexcept {
        if (schedule == nullptr) {
            return fail(errc::closed);
        }
        return schedule(ctx, prio, fn, arg);
    }

    [[nodiscard]] inline result<void> post_at(time_point when, priority prio, thunk_t fn,
                                              void* arg) const noexcept {
        if (schedule_at == nullptr) {
            return fail(errc::closed);
        }
        return schedule_at(ctx, when, prio, fn, arg);
    }

    [[nodiscard]] static inline coro_scheduler from_pool(worker_pool& pool) noexcept;
};

namespace this_coro {

struct stop_token_tag {};

[[nodiscard]] constexpr inline stop_token_tag stop_token() noexcept {
    return {};
}

} // namespace this_coro

template <typename T = void> class [[nodiscard]] co_task;

} // namespace mthread

namespace mthread::coro_detail {

[[nodiscard]] MTHREAD_CORO_API result<void>
schedule_standalone_timer(time_point when, coro_scheduler::thunk_t fn, void* arg) noexcept;

// RAII drop-safe wrapper placed inside worker_pool's unique_fn so dropped items still invoke
// fn(arg, true) when worker_pool::stop() deletes queued work without executing it.
struct drop_safe_thunk {
    coro_scheduler::thunk_t fn{nullptr};
    void* arg{nullptr};

    inline drop_safe_thunk(coro_scheduler::thunk_t f, void* a) noexcept : fn(f), arg(a) {}

    inline ~drop_safe_thunk() noexcept {
        if (fn != nullptr) {
            const auto f = std::exchange(fn, nullptr);
            f(arg, true);
        }
    }

    drop_safe_thunk(const drop_safe_thunk&) = delete;
    drop_safe_thunk& operator=(const drop_safe_thunk&) = delete;

    inline drop_safe_thunk(drop_safe_thunk&& other) noexcept
        : fn(std::exchange(other.fn, nullptr)), arg(std::exchange(other.arg, nullptr)) {}

    inline drop_safe_thunk& operator=(drop_safe_thunk&& other) noexcept {
        if (this != &other) {
            if (fn != nullptr) {
                const auto f = std::exchange(fn, nullptr);
                f(arg, true);
            }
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

struct ambient_ctx {
    stop_token tok{};
    coro_scheduler sched{};
    priority prio{priority::normal};
};

// Outcome codes for the single-atomic waiter winner CAS.
inline constexpr std::uint8_t waiter_waiting = 0;
inline constexpr std::uint8_t waiter_signalled = 1;
inline constexpr std::uint8_t waiter_cancelled = 2;
inline constexpr std::uint8_t waiter_timed_out = 3;

struct waiter_state {
    std::atomic<std::uint8_t> outcome{waiter_waiting};

    [[nodiscard]] inline bool try_win(std::uint8_t winner) noexcept {
        std::uint8_t expected = waiter_waiting;
        return outcome.compare_exchange_strong(expected, winner, std::memory_order_acq_rel,
                                               std::memory_order_acquire);
    }

    [[nodiscard]] inline std::uint8_t load() const noexcept {
        return outcome.load(std::memory_order_acquire);
    }

    inline void reset() noexcept { outcome.store(waiter_waiting, std::memory_order_release); }
};

inline void resume_handle_thunk(void* arg, bool /*dropped*/) noexcept {
    auto h = std::coroutine_handle<>::from_address(arg);
    if (h) {
        h.resume();
    }
}

inline void resume_with_scheduler(std::coroutine_handle<> h, const ambient_ctx& ctx) noexcept {
    if (!h) {
        return;
    }
    if (ctx.sched.valid()) {
        auto r = ctx.sched.post(ctx.prio, &resume_handle_thunk, h.address());
        if (r.has_value()) {
            return;
        }
    }
    // Fallback inline resume when scheduler rejects work (closed/exhausted) or none bound.
    h.resume();
}

// Shared timer target for timed (_in) awaits so a late timer never touches a destroyed awaiter.
// Uses a single waiter_state shared across signal, stop_waiter, and timer callbacks.
struct timer_cell {
    waiter_state state{};
    std::atomic<void*> handle_addr{nullptr};
    coro_scheduler sched{};
    priority prio{priority::normal};

    inline void fire(std::uint8_t winner) noexcept {
        if (!state.try_win(winner)) {
            return;
        }
        void* addr = handle_addr.exchange(nullptr, std::memory_order_acq_rel);
        if (addr == nullptr) {
            return;
        }
        auto h = std::coroutine_handle<>::from_address(addr);
        if (sched.valid()) {
            if (sched.post(prio, &resume_handle_thunk, addr).has_value()) {
                return;
            }
        }
        h.resume();
    }
};

struct timer_cell_thunk_arg {
    std::shared_ptr<timer_cell> cell;
};

inline void timer_cell_thunk(void* raw, bool dropped) noexcept {
    auto* box = static_cast<timer_cell_thunk_arg*>(raw);
    auto cell = std::move(box->cell);
    delete box;
    if (!dropped && cell) {
        cell->fire(waiter_timed_out);
    }
}

inline void arm_timer_cell(const std::shared_ptr<timer_cell>& cell, deadline d) noexcept {
    if (d.when() == time_point::max()) {
        return;
    }
    auto* box = new (std::nothrow) timer_cell_thunk_arg{.cell = cell};
    if (box == nullptr) {
        cell->fire(waiter_timed_out);
        return;
    }
    result<void> res = fail(errc::closed);
    if (cell->sched.valid() && cell->sched.schedule_at != nullptr) {
        res = cell->sched.post_at(d.when(), cell->prio, &timer_cell_thunk, box);
    } else {
        res = schedule_standalone_timer(d.when(), &timer_cell_thunk, box);
    }
    if (!res) {
        delete box;
        cell->fire(waiter_timed_out);
    }
}

// Shared helper to map waiter_state outcome -> result<void> with strict precedence:
// cancelled > timed_out.
[[nodiscard]] inline error waiter_error(std::uint8_t outcome, const stop_token& tok) noexcept {
    if (outcome == waiter_cancelled || tok.requested()) {
        return error{errc::cancelled};
    }
    return error{errc::timed_out};
}

template <typename Awaiter>
concept context_aware_awaiter = requires(Awaiter& a, const ambient_ctx& ctx) {
    { a.bind_coro_context(ctx) } noexcept;
};

struct co_promise_base {
    std::coroutine_handle<> continuation{std::noop_coroutine()};
    ambient_ctx ctx{};
    void (*on_complete)(void*) noexcept {nullptr};
    void* on_complete_arg{nullptr};

    struct final_awaiter {
        [[nodiscard]] inline bool await_ready() const noexcept { return false; }

        template <typename Promise>
        [[nodiscard]] inline std::coroutine_handle<>
        await_suspend(std::coroutine_handle<Promise> h) noexcept {
            auto& p = h.promise();
            auto cont = p.continuation;
            auto done_cb = p.on_complete;
            auto done_arg = p.on_complete_arg;
            if (done_cb != nullptr) {
                // Root driver callback takes ownership of destroying `h` before waking waiters.
                done_cb(done_arg);
                return std::noop_coroutine();
            }
            return cont ? cont : std::noop_coroutine();
        }

        inline void await_resume() noexcept {}
    };

    [[nodiscard]] inline std::suspend_always initial_suspend() noexcept { return {}; }
    [[nodiscard]] inline final_awaiter final_suspend() noexcept { return {}; }

    // NOLINTNEXTLINE(bugprone-exception-escape) -- terminates cleanly under -fno-exceptions
    inline void unhandled_exception() noexcept { std::terminate(); }

    template <typename Awaiter> [[nodiscard]] inline decltype(auto) await_transform(Awaiter&& aw) {
        if constexpr (context_aware_awaiter<std::remove_reference_t<Awaiter>>) {
            aw.bind_coro_context(ctx);
        }
        return std::forward<Awaiter>(aw);
    }

    [[nodiscard]] inline auto await_transform(this_coro::stop_token_tag) noexcept {
        struct token_awaiter {
            stop_token tok;
            [[nodiscard]] inline bool await_ready() const noexcept { return true; }
            inline void await_suspend(std::coroutine_handle<>) const noexcept {}
            [[nodiscard]] inline stop_token await_resume() const noexcept { return tok; }
        };
        return token_awaiter{.tok = ctx.tok};
    }

    template <typename U>
    [[nodiscard]] inline decltype(auto) await_transform(co_task<U>&& child) noexcept;
};

template <typename T> struct co_promise final : co_promise_base {
    result<T> outcome{fail(errc::misuse)};

    [[nodiscard]] inline co_task<T> get_return_object() noexcept;

    inline void return_value(result<T> res) noexcept { outcome = std::move(res); }

    template <typename U>
        requires(!std::same_as<std::remove_cvref_t<U>, result<T>>) &&
                (!std::same_as<std::remove_cvref_t<U>, std::unexpected<error>>) &&
                std::constructible_from<T, U&&>
    inline void return_value(U&& value) noexcept(std::is_nothrow_constructible_v<T, U&&>) {
        outcome.emplace(std::forward<U>(value));
    }

#if !MTHREAD_NO_EXCEPTIONS
    inline void unhandled_exception() noexcept { outcome = fail(error_from_current_exception()); }
#else
    static inline void* operator new(std::size_t n) noexcept {
        return ::operator new(n, std::nothrow);
    }
    static inline void operator delete(void* p) noexcept { ::operator delete(p); }
    [[nodiscard]] static inline co_task<T> get_return_object_on_allocation_failure() noexcept;
#endif
};

template <> struct co_promise<void> final : co_promise_base {
    result<void> outcome{ok()};

    [[nodiscard]] inline co_task<void> get_return_object() noexcept;

    // return_value(result<void>) only (no return_void()) so MTHREAD_CO_TRY_VOID compiles cleanly.
    inline void return_value(result<void> res) noexcept { outcome = res; }

#if !MTHREAD_NO_EXCEPTIONS
    inline void unhandled_exception() noexcept { outcome = fail(error_from_current_exception()); }
#else
    static inline void* operator new(std::size_t n) noexcept {
        return ::operator new(n, std::nothrow);
    }
    static inline void operator delete(void* p) noexcept { ::operator delete(p); }
    [[nodiscard]] static inline co_task<void> get_return_object_on_allocation_failure() noexcept;
#endif
};

// Note: co_promise<T> under !MTHREAD_NO_EXCEPTIONS inherits unhandled_exception() from base;
// hide it properly via distinct member definition above (fix base so no overload ambiguity).

} // namespace mthread::coro_detail

export namespace mthread {

inline coro_scheduler coro_scheduler::from_pool(worker_pool& pool) noexcept {
    auto sched_fn = [](void* ctx, priority prio, thunk_t fn, void* arg) noexcept -> result<void> {
        auto* p = static_cast<worker_pool*>(ctx);
        if (p == nullptr) {
            return fail(errc::closed);
        }
#if !MTHREAD_NO_EXCEPTIONS
        try {
            return p->post(prio, coro_detail::drop_safe_thunk{fn, arg});
        } catch (...) {
            return fail(errc::resource_exhausted);
        }
#else
        return p->post(prio, coro_detail::drop_safe_thunk{fn, arg});
#endif
    };
    auto sched_at_fn = [](void* ctx, time_point when, priority prio, thunk_t fn,
                          void* arg) noexcept -> result<void> {
        auto* p = static_cast<worker_pool*>(ctx);
        if (p == nullptr) {
            return fail(errc::closed);
        }
#if !MTHREAD_NO_EXCEPTIONS
        try {
            return p->post_at(when, prio, coro_detail::drop_safe_thunk{fn, arg});
        } catch (...) {
            return fail(errc::resource_exhausted);
        }
#else
        return p->post_at(when, prio, coro_detail::drop_safe_thunk{fn, arg});
#endif
    };
    auto in_fn = [](void* ctx) noexcept -> bool {
        auto* p = static_cast<worker_pool*>(ctx);
        return p != nullptr && p->in_worker();
    };
    return coro_scheduler{
        .ctx = &pool,
        .schedule = sched_fn,
        .schedule_at = sched_at_fn,
        .in_scheduler = in_fn,
    };
}

template <typename T> class [[nodiscard]] co_task {
public:
    using promise_type = coro_detail::co_promise<T>;
    using handle_type = std::coroutine_handle<promise_type>;

    inline co_task() noexcept = default;

    explicit inline co_task(handle_type handle) noexcept : handle_(handle) {}

    inline ~co_task() noexcept {
        if (handle_) {
            handle_.destroy();
        }
    }

    co_task(const co_task&) = delete;
    co_task& operator=(const co_task&) = delete;

    inline co_task(co_task&& other) noexcept
        : handle_(std::exchange(other.handle_, nullptr)),
          alloc_failed_(std::exchange(other.alloc_failed_, false)) {}

    inline co_task& operator=(co_task&& other) noexcept {
        if (this != &other) {
            if (handle_) {
                handle_.destroy();
            }
            handle_ = std::exchange(other.handle_, nullptr);
            alloc_failed_ = std::exchange(other.alloc_failed_, false);
        }
        return *this;
    }

    [[nodiscard]] inline bool valid() const noexcept { return handle_ != nullptr || alloc_failed_; }

    [[nodiscard]] inline bool allocation_failed() const noexcept { return alloc_failed_; }

    [[nodiscard]] static inline co_task failed_allocation() noexcept {
        co_task t;
        t.alloc_failed_ = true;
        return t;
    }

    // Internal handle transfer for coro entry points (async_scope, sync_wait, combinators, M4).
    [[nodiscard]] inline handle_type release_handle() noexcept {
        return std::exchange(handle_, nullptr);
    }

    [[nodiscard]] inline auto operator co_await() && noexcept {
        struct awaiter {
            co_task task;

            [[nodiscard]] inline bool await_ready() const noexcept {
                return task.alloc_failed_ || !task.handle_;
            }

            [[nodiscard]] inline std::coroutine_handle<>
            await_suspend(std::coroutine_handle<> caller) noexcept {
                task.handle_.promise().continuation = caller;
                return task.handle_;
            }

            [[nodiscard]] inline result<T> await_resume() noexcept {
                if (task.alloc_failed_) {
                    return fail(errc::resource_exhausted);
                }
                MTHREAD_REQUIRE(task.handle_ != nullptr);
                auto h = std::exchange(task.handle_, nullptr);
                auto res = std::move(h.promise().outcome);
                h.destroy();
                return res;
            }
        };
        return awaiter{std::move(*this)};
    }

private:
    handle_type handle_{nullptr};
    bool alloc_failed_{false};
};

// Non-blocking coroutine awaiter for mthread::task<T> (borrowed lvalue: never cancels on destroy).
template <typename T> [[nodiscard]] inline auto operator co_await(task<T>& t) noexcept {
    struct task_lvalue_awaiter {
        task<T>* target{nullptr};
        task_waiter waiter{};
        coro_detail::ambient_ctx ctx{};
        std::coroutine_handle<> caller{};

        inline void bind_coro_context(const coro_detail::ambient_ctx& c) noexcept { ctx = c; }

        static inline void on_done_cb(task_waiter* w) noexcept {
            auto* self = static_cast<task_lvalue_awaiter*>(w->ctx);
            coro_detail::resume_with_scheduler(self->caller, self->ctx);
        }

        [[nodiscard]] inline bool await_ready() const noexcept {
            MTHREAD_REQUIRE(target != nullptr);
            return target->done();
        }

        [[nodiscard]] inline bool await_suspend(std::coroutine_handle<> h) noexcept {
            caller = h;
            waiter.on_done = &on_done_cb;
            waiter.ctx = this;
            return target->register_waiter(waiter);
        }

        [[nodiscard]] inline result<T> await_resume() {
            target->unregister_waiter(waiter);
            return target->get();
        }
    };
    return task_lvalue_awaiter{.target = &t};
}

// Non-blocking coroutine awaiter for mthread::task<T> (owned rvalue: early destroy detaches
// without blocking a worker thread).
template <typename T> [[nodiscard]] inline auto operator co_await(task<T>&& t) noexcept {
    struct task_rvalue_awaiter {
        task<T> target;
        task_waiter waiter{};
        coro_detail::ambient_ctx ctx{};
        std::coroutine_handle<> caller{};
        bool registered{false};

        explicit inline task_rvalue_awaiter(task<T>&& in) noexcept : target(std::move(in)) {}

        inline ~task_rvalue_awaiter() noexcept {
            if (registered) {
                target.unregister_waiter(waiter);
                target.cancel_and_detach();
            }
        }

        task_rvalue_awaiter(const task_rvalue_awaiter&) = delete;
        task_rvalue_awaiter& operator=(const task_rvalue_awaiter&) = delete;
        task_rvalue_awaiter(task_rvalue_awaiter&&) = default;
        task_rvalue_awaiter& operator=(task_rvalue_awaiter&&) = delete;

        inline void bind_coro_context(const coro_detail::ambient_ctx& c) noexcept { ctx = c; }

        static inline void on_done_cb(task_waiter* w) noexcept {
            auto* self = static_cast<task_rvalue_awaiter*>(w->ctx);
            coro_detail::resume_with_scheduler(self->caller, self->ctx);
        }

        [[nodiscard]] inline bool await_ready() const noexcept { return target.done(); }

        [[nodiscard]] inline bool await_suspend(std::coroutine_handle<> h) noexcept {
            caller = h;
            waiter.on_done = &on_done_cb;
            waiter.ctx = this;
            registered = target.register_waiter(waiter);
            return registered;
        }

        [[nodiscard]] inline result<T> await_resume() {
            if (registered) {
                target.unregister_waiter(waiter);
                registered = false;
            }
            return target.get();
        }
    };
    return task_rvalue_awaiter{std::move(t)};
}

} // namespace mthread

namespace mthread::coro_detail {

template <typename U>
inline decltype(auto) co_promise_base::await_transform(co_task<U>&& child) noexcept {
    // Note: co_task<U> returned directly via operator co_await() above is used outside
    // co_promise_base; inside co_promise_base we use child_awaiter below to propagate ambient_ctx.
    struct child_awaiter {
        co_task<U> task;
        ambient_ctx parent_ctx;
        typename co_task<U>::handle_type transferred{nullptr};

        inline child_awaiter(co_task<U>&& t, ambient_ctx p) noexcept
            : task(std::move(t)), parent_ctx(std::move(p)) {}

        inline ~child_awaiter() noexcept {
            if (transferred) {
                transferred.destroy();
            }
        }

        child_awaiter(const child_awaiter&) = delete;
        child_awaiter& operator=(const child_awaiter&) = delete;
        inline child_awaiter(child_awaiter&& o) noexcept
            : task(std::move(o.task)), parent_ctx(std::move(o.parent_ctx)),
              transferred(std::exchange(o.transferred, nullptr)) {}
        child_awaiter& operator=(child_awaiter&&) = delete;

        [[nodiscard]] inline bool await_ready() const noexcept {
            return task.allocation_failed() || !task.valid();
        }

        [[nodiscard]] inline std::coroutine_handle<>
        await_suspend(std::coroutine_handle<> caller) noexcept {
            auto h = task.release_handle();
            h.promise().continuation = caller;
            if (!h.promise().ctx.tok.valid()) {
                h.promise().ctx.tok = parent_ctx.tok;
            }
            if (!h.promise().ctx.sched.valid()) {
                h.promise().ctx.sched = parent_ctx.sched;
                h.promise().ctx.prio = parent_ctx.prio;
            }
            transferred = h;
            return h;
        }

        [[nodiscard]] inline result<U> await_resume() noexcept {
            if (task.allocation_failed()) {
                return fail(errc::resource_exhausted);
            }
            auto h = std::exchange(transferred, nullptr);
            MTHREAD_REQUIRE(h != nullptr);
            auto res = std::move(h.promise().outcome);
            h.destroy();
            return res;
        }
    };
    return child_awaiter{std::move(child), ctx};
}

template <typename T> inline co_task<T> co_promise<T>::get_return_object() noexcept {
    return co_task<T>{std::coroutine_handle<co_promise<T>>::from_promise(*this)};
}

#if MTHREAD_NO_EXCEPTIONS
template <typename T>
inline co_task<T> co_promise<T>::get_return_object_on_allocation_failure() noexcept {
    return co_task<T>::failed_allocation();
}
#endif

inline co_task<void> co_promise<void>::get_return_object() noexcept {
    return co_task<void>{std::coroutine_handle<co_promise<void>>::from_promise(*this)};
}

#if MTHREAD_NO_EXCEPTIONS
inline co_task<void> co_promise<void>::get_return_object_on_allocation_failure() noexcept {
    return co_task<void>::failed_allocation();
}
#endif

} // namespace mthread::coro_detail
