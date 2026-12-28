module;
#include <mthread/macros.hpp>

export module mthread.coro:async_scope;

import std;
import mthread.core;
import mthread.exec;
import :co_task;

namespace mthread::coro_detail {

struct scope_join_waiter {
    std::coroutine_handle<> caller{};
    ambient_ctx ctx{};
    scope_join_waiter* next{nullptr};
};

struct async_scope_state {
    mutable std::mutex mtx;
    std::condition_variable cv;
    stop_source stop_src{};
    coro_scheduler sched{};
    std::size_t active_count{0};
    bool closed{false};
    error first_error{};
    scope_join_waiter* join_waiters{nullptr};

    explicit inline async_scope_state(coro_scheduler s, const stop_token& parent = {}) : sched(s) {
        if (parent.valid()) {
            stop_src.link(parent);
        }
    }

    inline void close() noexcept {
        std::scoped_lock lk(mtx);
        closed = true;
    }

    [[nodiscard]] inline bool is_closed() const noexcept {
        std::scoped_lock lk(mtx);
        return closed;
    }

    [[nodiscard]] inline std::size_t active() const noexcept {
        std::scoped_lock lk(mtx);
        return active_count;
    }

    inline void cancel_all() noexcept {
        {
            std::scoped_lock lk(mtx);
            closed = true;
        }
        (void)stop_src.request_stop();
    }

    inline void record_error(error err) noexcept {
        if (!err.is_error() || err == errc::cancelled) {
            return;
        }
        std::scoped_lock lk(mtx);
        if (!first_error.is_error()) {
            first_error = err;
        }
    }

    inline void finish_one() noexcept {
        scope_join_waiter* wake = nullptr;
        bool became_idle = false;
        {
            std::scoped_lock lk(mtx);
            MTHREAD_REQUIRE(active_count > 0);
            --active_count;
            if (active_count == 0) {
                became_idle = true;
                wake = std::exchange(join_waiters, nullptr);
                // Notify under lock so wait_idle_in cannot destroy `cv` before broadcast finishes.
                cv.notify_all();
            }
        }
        if (became_idle) {
            while (wake != nullptr) {
                scope_join_waiter* cur = wake;
                wake = cur->next;
                cur->next = nullptr;
                resume_with_scheduler(cur->caller, cur->ctx);
            }
        }
    }

    [[nodiscard]] inline result<void> wait_idle_in(deadline d) noexcept {
        if (sched.in_this_scheduler()) {
            return fail(errc::misuse);
        }
        std::unique_lock lk(mtx);
        while (active_count > 0) {
            if (d.when() == time_point::max()) {
                cv.wait(lk);
                continue;
            }
            const auto now = clock::now();
            if (now >= d.when()) {
                return fail(errc::timed_out);
            }
            const auto slice = std::min(d.when() - now, duration{std::chrono::hours{24}});
            (void)cv.wait_for(lk, slice);
        }
        if (first_error.is_error()) {
            return fail(first_error);
        }
        return ok();
    }

    [[nodiscard]] inline result<void> cancel_and_wait() noexcept {
        if (sched.in_this_scheduler()) {
            return fail(errc::misuse);
        }
        cancel_all();
        return wait_idle_in(deadline::never());
    }
};

template <typename T> struct scope_task_driver {
    std::shared_ptr<async_scope_state> scope;
    typename co_task<T>::handle_type handle{nullptr};

    static inline void on_complete(void* raw) noexcept {
        auto* self = static_cast<scope_task_driver*>(raw);
        // Copy scope shared_ptr to stack local, destroy coroutine frame FIRST, then decrement
        // active_count and wake joiners so no live frame locals remain during teardown.
        auto sc = std::move(self->scope);
        auto h = std::exchange(self->handle, nullptr);
        error err{};
        if (h) {
            if (!h.promise().outcome) {
                err = h.promise().outcome.error();
            }
            h.destroy();
        }
        delete self;
        if (sc) {
            if (err.is_error()) {
                sc->record_error(err);
            }
            sc->finish_one();
        }
    }

    static inline void start_thunk(void* raw, bool dropped) noexcept {
        auto* self = static_cast<scope_task_driver*>(raw);
        if (dropped) {
            auto sc = std::move(self->scope);
            auto h = std::exchange(self->handle, nullptr);
            if (h) {
                h.destroy();
            }
            delete self;
            if (sc) {
                sc->record_error(errc::cancelled);
                sc->finish_one();
            }
            return;
        }
        auto h = self->handle;
        h.resume();
    }
};

} // namespace mthread::coro_detail

export namespace mthread {

// Minimal opaque weak handle for Manual-Equivalence shutdown registries (frozen surface in v0.9.0).
class async_scope_ref {
public:
    inline async_scope_ref() noexcept = default;

    [[nodiscard]] inline bool expired() const noexcept { return state_.expired(); }

    [[nodiscard]] inline bool is_idle() const noexcept {
        if (auto s = state_.lock()) {
            return s->active() == 0;
        }
        return true;
    }

    inline void close() const noexcept {
        if (auto s = state_.lock()) {
            s->close();
        }
    }

    inline void cancel_all() const noexcept {
        if (auto s = state_.lock()) {
            s->cancel_all();
        }
    }

    [[nodiscard]] inline result<void> cancel_and_wait() const noexcept {
        if (auto s = state_.lock()) {
            return s->cancel_and_wait();
        }
        return ok();
    }

    [[nodiscard]] inline result<void> wait_idle_in(deadline d) const noexcept {
        if (auto s = state_.lock()) {
            return s->wait_idle_in(d);
        }
        return ok();
    }

private:
    friend class async_scope;

    explicit inline async_scope_ref(std::weak_ptr<coro_detail::async_scope_state> state) noexcept
        : state_(std::move(state)) {}

    std::weak_ptr<coro_detail::async_scope_state> state_;
};

// Move-only structured concurrency scope for coroutines.
// Mirrors task_scope (run, token, cancel_all) plus co_await join() and safe shutdown helpers.
class async_scope {
public:
    inline async_scope()
        : state_(std::make_shared<coro_detail::async_scope_state>(coro_scheduler{})) {}

    explicit inline async_scope(worker_pool& pool, const stop_token& parent = {})
        : state_(std::make_shared<coro_detail::async_scope_state>(coro_scheduler::from_pool(pool),
                                                                  parent)) {}

    explicit inline async_scope(coro_scheduler sched, const stop_token& parent = {})
        : state_(std::make_shared<coro_detail::async_scope_state>(sched, parent)) {}

    [[nodiscard]] static inline async_scope make_closed(coro_scheduler sched,
                                                        const stop_token& parent = {}) {
        async_scope s{sched, parent};
        s.close();
        return s;
    }

    inline ~async_scope() noexcept {
        if (state_) {
            state_->close();
            if (state_->active() > 0) {
                MTHREAD_REQUIRE(!state_->sched.in_this_scheduler());
                (void)state_->cancel_and_wait();
            }
        }
    }

    async_scope(const async_scope&) = delete;
    async_scope& operator=(const async_scope&) = delete;

    inline async_scope(async_scope&&) noexcept = default;

    inline async_scope& operator=(async_scope&& other) noexcept {
        if (this != &other) {
            if (state_) {
                state_->close();
                if (state_->active() > 0) {
                    MTHREAD_REQUIRE(!state_->sched.in_this_scheduler());
                    (void)state_->cancel_and_wait();
                }
            }
            state_ = std::move(other.state_);
        }
        return *this;
    }

    inline void close() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        state_->close();
    }

    [[nodiscard]] inline bool is_closed() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->is_closed();
    }

    inline void cancel_all() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        state_->cancel_all();
    }

    [[nodiscard]] inline std::size_t active() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->active();
    }

    [[nodiscard]] inline stop_token token() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->stop_src.token();
    }

    [[nodiscard]] inline async_scope_ref ref() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return async_scope_ref{state_};
    }

    template <typename T> [[nodiscard]] result<void> run(co_task<T> task) {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (task.allocation_failed()) {
            return fail(errc::resource_exhausted);
        }
        MTHREAD_REQUIRE(task.valid());
        {
            std::scoped_lock lk(state_->mtx);
            if (state_->closed) {
                return fail(errc::closed);
            }
            ++state_->active_count;
        }

        auto* driver = new (std::nothrow) coro_detail::scope_task_driver<T>{
            .scope = state_,
            .handle = task.release_handle(),
        };
        if (driver == nullptr) {
            state_->finish_one();
            return fail(errc::resource_exhausted);
        }

        auto& p = driver->handle.promise();
        p.ctx.tok = state_->stop_src.token();
        p.ctx.sched = state_->sched;
        p.ctx.prio = priority::normal;
        p.on_complete = &coro_detail::scope_task_driver<T>::on_complete;
        p.on_complete_arg = driver;

        if (!state_->sched.valid()) {
            coro_detail::scope_task_driver<T>::start_thunk(driver, false);
            return ok();
        }
        auto sched_res = state_->sched.post(
            priority::normal, &coro_detail::scope_task_driver<T>::start_thunk, driver);
        if (!sched_res) {
            auto h = std::exchange(driver->handle, nullptr);
            auto sc = std::move(driver->scope);
            delete driver;
            if (h) {
                h.destroy();
            }
            if (sc) {
                sc->finish_one();
            }
            return fail(sched_res.error());
        }
        return ok();
    }

    [[nodiscard]] inline auto join() noexcept {
        struct join_awaiter {
            std::shared_ptr<coro_detail::async_scope_state> state;
            coro_detail::scope_join_waiter waiter{};

            inline void bind_coro_context(const coro_detail::ambient_ctx& ctx) noexcept {
                waiter.ctx = ctx;
            }

            [[nodiscard]] inline bool await_ready() const noexcept {
                MTHREAD_REQUIRE(state != nullptr);
                return state->active() == 0;
            }

            [[nodiscard]] inline bool await_suspend(std::coroutine_handle<> h) noexcept {
                waiter.caller = h;
                std::scoped_lock lk(state->mtx);
                if (state->active_count == 0) {
                    return false;
                }
                waiter.next = state->join_waiters;
                state->join_waiters = &waiter;
                return true;
            }

            [[nodiscard]] inline result<void> await_resume() const noexcept {
                std::scoped_lock lk(state->mtx);
                if (state->first_error.is_error()) {
                    return fail(state->first_error);
                }
                return ok();
            }
        };
        MTHREAD_REQUIRE(state_ != nullptr);
        return join_awaiter{.state = state_};
    }

    [[nodiscard]] inline result<void> wait_idle_in(deadline d) noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->wait_idle_in(d);
    }

    [[nodiscard]] inline result<void> cancel_and_wait() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->cancel_and_wait();
    }

private:
    std::shared_ptr<coro_detail::async_scope_state> state_;
};

} // namespace mthread
