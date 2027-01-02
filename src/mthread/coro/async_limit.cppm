module;
#include <mthread/macros.hpp>

export module mthread.coro:async_limit;

import std;
import mthread.core;
import :co_task;

namespace mthread::coro_detail {

struct async_limit_waiter {
    waiter_state state{};
    timer_cell_ptr cell{};
    std::coroutine_handle<> caller{};
    ambient_ctx ctx{};
    async_limit_waiter* prev{nullptr};
    async_limit_waiter* next{nullptr};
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

struct async_limit_state {
    std::mutex mtx;
    std::size_t available{0};
    async_limit_waiter* head{nullptr};
    async_limit_waiter* tail{nullptr};

    explicit inline async_limit_state(std::size_t slots) noexcept : available(slots) {}

    inline void push(async_limit_waiter* w) noexcept {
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

    inline void unlink(async_limit_waiter* w) noexcept {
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

    inline void release_one() noexcept {
        async_limit_waiter* wake = nullptr;
        {
            std::scoped_lock lk(mtx);
            while (head != nullptr) {
                auto* w = head;
                unlink(w);
                if (w->try_win(waiter_signalled)) {
                    wake = w;
                    break;
                }
            }
            if (wake == nullptr) {
                ++available;
            }
        }
        if (wake != nullptr) {
            wake->resume_now();
        }
    }
};

} // namespace mthread::coro_detail

export namespace mthread {

class async_limit;

class [[nodiscard]] async_limit_guard {
public:
    inline async_limit_guard() noexcept = default;
    inline ~async_limit_guard() noexcept { release(); }

    async_limit_guard(const async_limit_guard&) = delete;
    async_limit_guard& operator=(const async_limit_guard&) = delete;

    inline async_limit_guard(async_limit_guard&& other) noexcept
        : state_(std::move(other.state_)) {}

    inline async_limit_guard& operator=(async_limit_guard&& other) noexcept {
        if (this != &other) {
            release();
            state_ = std::move(other.state_);
        }
        return *this;
    }

    inline void release() noexcept {
        if (state_) {
            const auto st = std::move(state_);
            st->release_one();
        }
    }

    [[nodiscard]] inline bool active() const noexcept { return state_ != nullptr; }

private:
    friend class async_limit;

    explicit inline async_limit_guard(
        std::shared_ptr<coro_detail::async_limit_state> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<coro_detail::async_limit_state> state_;
};

// Move-only async counting semaphore with intrusive zero-alloc FIFO waiters.
class async_limit {
    explicit inline async_limit(std::shared_ptr<coro_detail::async_limit_state> state) noexcept
        : state_(std::move(state)) {}

public:
    explicit inline async_limit(std::size_t slots) {
        MTHREAD_REQUIRE(slots > 0);
        state_ = std::make_shared<coro_detail::async_limit_state>(slots);
    }

    inline ~async_limit() noexcept = default;

    async_limit(const async_limit&) = delete;
    async_limit& operator=(const async_limit&) = delete;

    inline async_limit(async_limit&&) noexcept = default;
    inline async_limit& operator=(async_limit&&) noexcept = default;

    [[nodiscard]] static inline result<async_limit> create(std::size_t slots) {
        if (slots == 0) {
            return fail(errc::invalid_argument);
        }
        return ok(async_limit{std::make_shared<coro_detail::async_limit_state>(slots)});
    }

    [[nodiscard]] inline std::optional<async_limit_guard> try_hold() {
        MTHREAD_REQUIRE(state_ != nullptr);
        std::scoped_lock lk(state_->mtx);
        if (state_->available == 0) {
            return std::nullopt;
        }
        --state_->available;
        return async_limit_guard{state_};
    }

    [[nodiscard]] inline auto hold_in(deadline d, const stop_token& tok = {}) {
        MTHREAD_REQUIRE(state_ != nullptr);
        struct hold_awaiter {
            std::shared_ptr<coro_detail::async_limit_state> state;
            deadline dl;
            stop_token tok;
            coro_detail::async_limit_waiter waiter{};
            stop_waiter sw{};
            bool sw_reg{false};
            bool maybe_queued{false};
            bool acquired_fast{false};
            bool immediate_done{false};
            error immediate_err{};

            inline hold_awaiter(std::shared_ptr<coro_detail::async_limit_state> st, deadline ddl,
                                stop_token tk) noexcept
                : state(std::move(st)), dl(ddl), tok(std::move(tk)) {}

            inline void unlink_if_queued() noexcept {
                if (maybe_queued) {
                    std::scoped_lock lk(state->mtx);
                    state->unlink(&waiter);
                    maybe_queued = false;
                }
            }

            inline ~hold_awaiter() noexcept {
                if (sw_reg) {
                    unregister_stop_waiter(tok, sw);
                }
                if (waiter.cell) {
                    (void)waiter.cell->state.try_win(coro_detail::waiter_cancelled);
                    waiter.cell->handle_addr.store(nullptr, std::memory_order_release);
                }
                unlink_if_queued();
            }

            hold_awaiter(const hold_awaiter&) = delete;
            hold_awaiter& operator=(const hold_awaiter&) = delete;
            inline hold_awaiter(hold_awaiter&& o) noexcept
                : state(std::move(o.state)), dl(o.dl), tok(std::move(o.tok)),
                  sw_reg(std::exchange(o.sw_reg, false)), acquired_fast(o.acquired_fast),
                  immediate_done(o.immediate_done), immediate_err(o.immediate_err) {
                waiter.ctx = o.waiter.ctx;
            }
            hold_awaiter& operator=(hold_awaiter&&) = delete;

            inline void bind_coro_context(const coro_detail::ambient_ctx& ctx) noexcept {
                waiter.ctx = ctx;
            }

            static inline void on_stop(stop_waiter* w) noexcept {
                auto* self = static_cast<hold_awaiter*>(w->ctx);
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
                if (tok.requested()) {
                    immediate_done = true;
                    immediate_err = errc::cancelled;
                    return true;
                }
                {
                    std::scoped_lock lk(state->mtx);
                    if (state->available > 0) {
                        --state->available;
                        acquired_fast = true;
                        immediate_done = true;
                        return true;
                    }
                }
                if (dl.expired()) {
                    immediate_done = true;
                    immediate_err = errc::timed_out;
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
                        immediate_err = errc::cancelled;
                        return false;
                    }
                }
                coro_detail::timer_cell_ptr local_cell;
                bool pushed = false;
                bool alloc_failed = false;
                {
                    std::scoped_lock lk(state->mtx);
                    if (state->available > 0) {
                        --state->available;
                        acquired_fast = true;
                        immediate_done = true;
                    } else if (waiter.outcome() != coro_detail::waiter_waiting) {
                        immediate_done = true;
                        immediate_err = errc::cancelled;
                    } else {
                        if (local_dl.when() != time_point::max()) {
                            local_cell = coro_detail::try_make_timer_cell(h, waiter.ctx);
                            if (!local_cell) {
                                alloc_failed = true;
                                immediate_done = true;
                                immediate_err = errc::resource_exhausted;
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

            [[nodiscard]] inline result<async_limit_guard> await_resume() noexcept {
                if (sw_reg) {
                    unregister_stop_waiter(tok, sw);
                    sw_reg = false;
                }
                if (immediate_done) {
                    if (acquired_fast) {
                        return ok(async_limit_guard{state});
                    }
                    return fail(immediate_err);
                }
                const auto out = waiter.outcome();
                if (out == coro_detail::waiter_signalled) {
                    maybe_queued = false;
                    return ok(async_limit_guard{state});
                }
                unlink_if_queued();
                return fail(coro_detail::waiter_error(out, tok, waiter.cell.get()));
            }
        };
        return hold_awaiter{state_, d, tok};
    }

    [[nodiscard]] inline auto hold(const stop_token& tok = {}) {
        return hold_in(deadline::never(), tok);
    }

private:
    std::shared_ptr<coro_detail::async_limit_state> state_;
};

} // namespace mthread
