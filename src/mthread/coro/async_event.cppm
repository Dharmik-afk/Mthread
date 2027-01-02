module;
#include <mthread/macros.hpp>

export module mthread.coro:async_event;

import std;
import mthread.core;
import :co_task;

namespace mthread::coro_detail {

struct async_event_waiter {
    coro_detail::waiter_state state{};
    timer_cell_ptr cell{};
    std::coroutine_handle<> caller{};
    ambient_ctx ctx{};
    async_event_waiter* prev{nullptr};
    async_event_waiter* next{nullptr};
    bool queued{false};

    [[nodiscard]] inline bool try_win(std::uint8_t winner) noexcept {
        return cell ? cell->state.try_win(winner) : state.try_win(winner);
    }

    [[nodiscard]] inline std::uint8_t outcome() const noexcept {
        return cell ? cell->state.load() : state.load();
    }

    inline void resume_now() noexcept {
        if (cell) {
            void* addr = cell->handle_addr.exchange(nullptr, std::memory_order_acq_rel);
            if (addr != nullptr) {
                resume_with_scheduler(std::coroutine_handle<>::from_address(addr), ctx);
            }
            return;
        }
        resume_with_scheduler(caller, ctx);
    }
};

struct async_event_state {
    mutable std::mutex mtx;
    bool signalled{false};
    async_event_waiter* head{nullptr};
    async_event_waiter* tail{nullptr};

    inline void push(async_event_waiter* w) noexcept {
        w->prev = tail;
        w->next = nullptr;
        if (tail != nullptr) {
            tail->next = w;
        } else {
            head = w;
        }
        tail = w;
        w->queued = true;
    }

    inline void unlink(async_event_waiter* w) noexcept {
        if (!w->queued) {
            return;
        }
        if (w->prev != nullptr) {
            w->prev->next = w->next;
        } else {
            head = w->next;
        }
        if (w->next != nullptr) {
            w->next->prev = w->prev;
        } else {
            tail = w->prev;
        }
        w->prev = nullptr;
        w->next = nullptr;
        w->queued = false;
    }

    inline void set() noexcept {
        async_event_waiter* wake_list = nullptr;
        {
            std::scoped_lock lk(mtx);
            signalled = true;
            while (head != nullptr) {
                auto* w = head;
                unlink(w);
                if (w->try_win(waiter_signalled)) {
                    w->next = wake_list;
                    wake_list = w;
                }
            }
        }
        while (wake_list != nullptr) {
            auto* next = wake_list->next;
            wake_list->next = nullptr;
            wake_list->resume_now();
            wake_list = next;
        }
    }

    inline void reset() noexcept {
        std::scoped_lock lk(mtx);
        signalled = false;
    }

    [[nodiscard]] inline bool is_set() const noexcept {
        std::scoped_lock lk(mtx);
        return signalled;
    }
};

} // namespace mthread::coro_detail

export namespace mthread {

// Move-only manual-reset async event with zero-alloc intrusive waiter wakeup.
class async_event {
public:
    inline async_event() : state_(std::make_shared<coro_detail::async_event_state>()) {}
    inline ~async_event() noexcept = default;

    async_event(const async_event&) = delete;
    async_event& operator=(const async_event&) = delete;

    inline async_event(async_event&&) noexcept = default;
    inline async_event& operator=(async_event&&) noexcept = default;

    inline void set() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        state_->set();
    }

    inline void reset() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        state_->reset();
    }

    [[nodiscard]] inline bool is_set() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->is_set();
    }

    [[nodiscard]] inline auto await_in(deadline d, const stop_token& tok = {}) {
        MTHREAD_REQUIRE(state_ != nullptr);
        struct event_awaiter {
            std::shared_ptr<coro_detail::async_event_state> state;
            deadline dl;
            stop_token tok;
            coro_detail::async_event_waiter waiter{};
            stop_waiter sw{};
            bool sw_reg{false};
            bool maybe_queued{false};
            bool immediate_done{false};
            result<void> immediate_res{ok()};

            inline event_awaiter(std::shared_ptr<coro_detail::async_event_state> st, deadline ddl,
                                 stop_token tk) noexcept
                : state(std::move(st)), dl(ddl), tok(std::move(tk)) {}

            inline void unlink_if_queued() noexcept {
                if (maybe_queued) {
                    std::scoped_lock lk(state->mtx);
                    state->unlink(&waiter);
                    maybe_queued = false;
                }
            }

            inline ~event_awaiter() noexcept {
                if (sw_reg) {
                    unregister_stop_waiter(tok, sw);
                }
                if (waiter.cell) {
                    (void)waiter.cell->state.try_win(coro_detail::waiter_cancelled);
                    waiter.cell->handle_addr.store(nullptr, std::memory_order_release);
                }
                unlink_if_queued();
            }

            event_awaiter(const event_awaiter&) = delete;
            event_awaiter& operator=(const event_awaiter&) = delete;
            inline event_awaiter(event_awaiter&& o) noexcept
                : state(std::move(o.state)), dl(o.dl), tok(std::move(o.tok)),
                  sw_reg(std::exchange(o.sw_reg, false)), immediate_done(o.immediate_done),
                  immediate_res(o.immediate_res) {
                waiter.ctx = o.waiter.ctx;
            }
            event_awaiter& operator=(event_awaiter&&) = delete;

            inline void bind_coro_context(const coro_detail::ambient_ctx& ctx) noexcept {
                waiter.ctx = ctx;
            }

            static inline void on_stop(stop_waiter* w) noexcept {
                auto* self = static_cast<event_awaiter*>(w->ctx);
                bool do_resume = false;
                {
                    std::scoped_lock lk(self->state->mtx);
                    if (self->waiter.queued) {
                        self->state->unlink(&self->waiter);
                        do_resume = self->waiter.try_win(coro_detail::waiter_cancelled);
                    } else {
                        (void)self->waiter.try_win(coro_detail::waiter_cancelled);
                    }
                }
                if (do_resume) {
                    self->waiter.resume_now();
                }
            }

            [[nodiscard]] inline bool await_ready() noexcept {
                if (state->is_set()) {
                    immediate_done = true;
                    immediate_res = ok();
                    return true;
                }
                if (tok.requested()) {
                    immediate_done = true;
                    immediate_res = fail(errc::cancelled);
                    return true;
                }
                if (dl.expired()) {
                    immediate_done = true;
                    immediate_res = fail(errc::timed_out);
                    return true;
                }
                return false;
            }

            [[nodiscard]] inline bool await_suspend(std::coroutine_handle<> h) noexcept {
                waiter.caller = h;
                const deadline local_dl = dl;
                // Register stop_waiter before publishing `&waiter` so we never touch `this`
                // after another thread can resume and destroy the coroutine frame.
                if (tok.valid()) {
                    sw.ctx = this;
                    sw.callback = &on_stop;
                    sw_reg = true;
                    if (!register_stop_waiter(tok, sw)) {
                        sw_reg = false;
                        immediate_done = true;
                        immediate_res = fail(errc::cancelled);
                        return false;
                    }
                }
                coro_detail::timer_cell_ptr local_cell;
                bool pushed = false;
                bool alloc_failed = false;
                {
                    std::scoped_lock lk(state->mtx);
                    if (state->signalled) {
                        immediate_done = true;
                        immediate_res = ok();
                    } else if (waiter.outcome() != coro_detail::waiter_waiting) {
                        immediate_done = true;
                        immediate_res = fail(errc::cancelled);
                    } else {
                        if (local_dl.when() != time_point::max()) {
                            local_cell = coro_detail::try_make_timer_cell(h, waiter.ctx);
                            if (!local_cell) {
                                alloc_failed = true;
                                immediate_done = true;
                                immediate_res = fail(errc::resource_exhausted);
                            } else {
                                waiter.cell = local_cell;
                            }
                        }
                        if (!alloc_failed) {
                            state->push(&waiter);
                            maybe_queued = true;
                            pushed = true;
                        }
                    }
                }
                if (!pushed) {
                    if (sw_reg) {
                        unregister_stop_waiter(tok, sw);
                        sw_reg = false;
                    }
                    return false;
                }
                if (local_cell && local_cell->state.load() == coro_detail::waiter_waiting) {
                    coro_detail::arm_timer_cell(local_cell, local_dl);
                }
                return true;
            }

            [[nodiscard]] inline result<void> await_resume() noexcept {
                if (sw_reg) {
                    unregister_stop_waiter(tok, sw);
                    sw_reg = false;
                }
                if (immediate_done) {
                    return immediate_res;
                }
                const auto out = waiter.outcome();
                if (out == coro_detail::waiter_signalled) {
                    maybe_queued = false;
                    return ok();
                }
                unlink_if_queued();
                return fail(coro_detail::waiter_error(out, tok, waiter.cell.get()));
            }
        };
        return event_awaiter{state_, d, tok};
    }

    [[nodiscard]] inline auto await(const stop_token& tok = {}) {
        return await_in(deadline::never(), tok);
    }

private:
    std::shared_ptr<coro_detail::async_event_state> state_;
};

} // namespace mthread
