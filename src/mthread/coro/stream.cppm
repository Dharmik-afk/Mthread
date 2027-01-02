module;
#include <mthread/macros.hpp>

export module mthread.coro:stream;

import std;
import mthread.core;
import :co_task;

namespace mthread::coro_detail {

template <typename U> [[nodiscard]] inline U take_optional(std::optional<U>& opt) noexcept {
    if (!opt.has_value()) {
        std::abort();
    }
    return std::move(*opt);
}

template <typename T> struct stream_waiter {
    enum class kind_t : std::uint8_t { put, get };

    kind_t kind{kind_t::get};
    std::optional<T> value{};
    std::uint8_t closed_flag{0};
    waiter_state state{};
    timer_cell_ptr cell{};
    std::coroutine_handle<> caller{};
    ambient_ctx ctx{};
    stream_waiter* prev{nullptr};
    stream_waiter* next{nullptr};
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

template <typename T> struct stream_state {
    mutable std::mutex mtx;
    std::vector<std::optional<T>> ring;
    std::size_t head{0};
    std::size_t tail{0};
    std::size_t count{0};
    std::size_t cap{0};
    bool closed{false};
    stream_waiter<T>* put_head{nullptr};
    stream_waiter<T>* put_tail{nullptr};
    stream_waiter<T>* get_head{nullptr};
    stream_waiter<T>* get_tail{nullptr};

    explicit inline stream_state(std::size_t capacity) : ring(capacity), cap(capacity) {}

    inline void push_put(stream_waiter<T>* w) noexcept {
        w->prev = put_tail;
        w->next = nullptr;
        if (put_tail != nullptr) {
            put_tail->next = w;
        } else {
            put_head = w;
        }
        put_tail = w;
        w->queued = true;
    }

    inline void push_get(stream_waiter<T>* w) noexcept {
        w->prev = get_tail;
        w->next = nullptr;
        if (get_tail != nullptr) {
            get_tail->next = w;
        } else {
            get_head = w;
        }
        get_tail = w;
        w->queued = true;
    }

    inline void unlink_put(stream_waiter<T>* w) noexcept {
        if (!w->queued) {
            return;
        }
        if (w->prev != nullptr) {
            w->prev->next = w->next;
        } else {
            put_head = w->next;
        }
        if (w->next != nullptr) {
            w->next->prev = w->prev;
        } else {
            put_tail = w->prev;
        }
        w->prev = nullptr;
        w->next = nullptr;
        w->queued = false;
    }

    inline void unlink_get(stream_waiter<T>* w) noexcept {
        if (!w->queued) {
            return;
        }
        if (w->prev != nullptr) {
            w->prev->next = w->next;
        } else {
            get_head = w->next;
        }
        if (w->next != nullptr) {
            w->next->prev = w->prev;
        } else {
            get_tail = w->prev;
        }
        w->prev = nullptr;
        w->next = nullptr;
        w->queued = false;
    }

    inline stream_waiter<T>* pop_live_put() noexcept {
        while (put_head != nullptr) {
            auto* w = put_head;
            unlink_put(w);
            if (w->try_win(waiter_signalled)) {
                return w;
            }
        }
        return nullptr;
    }

    inline stream_waiter<T>* pop_live_get() noexcept {
        while (get_head != nullptr) {
            auto* w = get_head;
            unlink_get(w);
            if (w->try_win(waiter_signalled)) {
                return w;
            }
        }
        return nullptr;
    }

    inline stream_waiter<T>* peek_waiting_get() noexcept {
        while (get_head != nullptr) {
            auto* w = get_head;
            if (w->outcome() == waiter_waiting) {
                return w;
            }
            unlink_get(w);
        }
        return nullptr;
    }

    inline stream_waiter<T>* peek_waiting_put() noexcept {
        while (put_head != nullptr) {
            auto* w = put_head;
            if (w->outcome() == waiter_waiting) {
                return w;
            }
            unlink_put(w);
        }
        return nullptr;
    }
};

} // namespace mthread::coro_detail

export namespace mthread {

// Move-only bounded async FIFO channel with drain-on-close and zero-alloc contended handoffs.
template <typename T> class stream {
    explicit inline stream(std::shared_ptr<coro_detail::stream_state<T>> state) noexcept
        : state_(std::move(state)) {}

public:
    explicit inline stream(std::size_t capacity) {
        MTHREAD_REQUIRE(capacity > 0);
        state_ = std::make_shared<coro_detail::stream_state<T>>(capacity);
    }

    inline ~stream() noexcept = default;

    stream(const stream&) = delete;
    stream& operator=(const stream&) = delete;

    inline stream(stream&&) noexcept = default;
    inline stream& operator=(stream&&) noexcept = default;

    [[nodiscard]] static inline result<stream<T>> create(std::size_t capacity) {
        if (capacity == 0) {
            return fail(errc::invalid_argument);
        }
        return ok(stream<T>{std::make_shared<coro_detail::stream_state<T>>(capacity)});
    }

    [[nodiscard]] inline result<void> try_put(T value) {
        MTHREAD_REQUIRE(state_ != nullptr);
        coro_detail::stream_waiter<T>* wake_get = nullptr;
        {
            std::scoped_lock lk(state_->mtx);
            if (state_->closed) {
                return fail(errc::closed);
            }
            while (auto* g = state_->peek_waiting_get()) {
                // Move before winning waiter_signalled so a throwing T move never strands `g`.
                g->value.emplace(std::move(value));
                if (g->try_win(coro_detail::waiter_signalled)) {
                    state_->unlink_get(g);
                    wake_get = g;
                    break;
                }
                value = coro_detail::take_optional(g->value);
                g->value.reset();
                state_->unlink_get(g);
            }
            if (wake_get == nullptr) {
                if (state_->count < state_->cap) {
                    // NOLINTNEXTLINE(bugprone-use-after-move) -- restored when try_win() fails
                    state_->ring[state_->tail].emplace(std::move(value));
                    state_->tail = (state_->tail + 1) % state_->cap;
                    ++state_->count;
                } else {
                    return fail(errc::would_block);
                }
            }
        }
        if (wake_get != nullptr) {
            wake_get->resume_now();
        }
        return ok();
    }

    [[nodiscard]] inline result<T> try_get() {
        MTHREAD_REQUIRE(state_ != nullptr);
        std::optional<T> out;
        coro_detail::stream_waiter<T>* wake_put = nullptr;
        {
            std::scoped_lock lk(state_->mtx);
            if (state_->count > 0) {
                out.emplace(coro_detail::take_optional(state_->ring[state_->head]));
                state_->ring[state_->head].reset();
                state_->head = (state_->head + 1) % state_->cap;
                --state_->count;
                while (auto* p = state_->peek_waiting_put()) {
                    // Construct into ring slot before signalling `p` so throwing moves stay intact.
                    state_->ring[state_->tail].emplace(coro_detail::take_optional(p->value));
                    if (p->try_win(coro_detail::waiter_signalled)) {
                        p->value.reset();
                        state_->unlink_put(p);
                        state_->tail = (state_->tail + 1) % state_->cap;
                        ++state_->count;
                        wake_put = p;
                        break;
                    }
                    p->value.emplace(coro_detail::take_optional(state_->ring[state_->tail]));
                    state_->ring[state_->tail].reset();
                    state_->unlink_put(p);
                }
            } else if (state_->closed) {
                return fail(errc::closed);
            } else {
                return fail(errc::would_block);
            }
        }
        if (wake_put != nullptr) {
            wake_put->resume_now();
        }
        return ok(coro_detail::take_optional(out));
    }

    [[nodiscard]] inline auto put_in(deadline d, T value, const stop_token& tok = {}) {
        MTHREAD_REQUIRE(state_ != nullptr);
        struct put_awaiter {
            std::shared_ptr<coro_detail::stream_state<T>> state;
            deadline dl;
            stop_token tok;
            coro_detail::stream_waiter<T> waiter{};
            stop_waiter sw{};
            bool sw_reg{false};
            bool maybe_queued{false};
            bool immediate_done{false};
            result<void> immediate_res{ok()};

            inline put_awaiter(std::shared_ptr<coro_detail::stream_state<T>> st, deadline ddl,
                               stop_token tk, T&& val)
                : state(std::move(st)), dl(ddl), tok(std::move(tk)) {
                waiter.kind = coro_detail::stream_waiter<T>::kind_t::put;
                waiter.value.emplace(std::move(val));
            }

            inline void unlink_if_queued() noexcept {
                if (maybe_queued) {
                    std::scoped_lock lk(state->mtx);
                    state->unlink_put(&waiter);
                    maybe_queued = false;
                }
            }

            inline ~put_awaiter() noexcept {
                if (sw_reg) {
                    unregister_stop_waiter(tok, sw);
                }
                if (waiter.cell) {
                    (void)waiter.cell->state.try_win(coro_detail::waiter_cancelled);
                    waiter.cell->handle_addr.store(nullptr, std::memory_order_release);
                }
                unlink_if_queued();
            }

            put_awaiter(const put_awaiter&) = delete;
            put_awaiter& operator=(const put_awaiter&) = delete;
            inline put_awaiter(put_awaiter&& o) noexcept
                : state(std::move(o.state)), dl(o.dl), tok(std::move(o.tok)),
                  sw_reg(std::exchange(o.sw_reg, false)), immediate_done(o.immediate_done),
                  immediate_res(o.immediate_res) {
                waiter.kind = o.waiter.kind;
                waiter.value = std::move(o.waiter.value);
                waiter.ctx = o.waiter.ctx;
            }
            put_awaiter& operator=(put_awaiter&&) = delete;

            inline void bind_coro_context(const coro_detail::ambient_ctx& ctx) noexcept {
                waiter.ctx = ctx;
            }

            static inline void on_stop(stop_waiter* w) noexcept {
                auto* self = static_cast<put_awaiter*>(w->ctx);
                bool do_resume = false;
                {
                    std::scoped_lock lk(self->state->mtx);
                    if (self->waiter.queued) {
                        self->state->unlink_put(&self->waiter);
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
                    immediate_res = fail(errc::cancelled);
                    return true;
                }
                coro_detail::stream_waiter<T>* wake_get = nullptr;
                {
                    std::scoped_lock lk(state->mtx);
                    if (state->closed) {
                        immediate_done = true;
                        immediate_res = fail(errc::closed);
                        return true;
                    }
                    if (auto* g = state->pop_live_get()) {
                        g->value.emplace(coro_detail::take_optional(waiter.value));
                        waiter.value.reset();
                        wake_get = g;
                        immediate_done = true;
                        immediate_res = ok();
                    } else if (state->count < state->cap) {
                        state->ring[state->tail].emplace(coro_detail::take_optional(waiter.value));
                        waiter.value.reset();
                        state->tail = (state->tail + 1) % state->cap;
                        ++state->count;
                        immediate_done = true;
                        immediate_res = ok();
                        return true;
                    } else if (dl.expired()) {
                        immediate_done = true;
                        immediate_res = fail(errc::timed_out);
                        return true;
                    }
                }
                if (wake_get != nullptr) {
                    wake_get->resume_now();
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
                coro_detail::stream_waiter<T>* wake_get = nullptr;
                bool pushed = false;
                bool alloc_failed = false;
                {
                    std::scoped_lock lk(state->mtx);
                    if (state->closed) {
                        immediate_done = true;
                        immediate_res = fail(errc::closed);
                    } else if (auto* g = state->pop_live_get()) {
                        g->value.emplace(coro_detail::take_optional(waiter.value));
                        waiter.value.reset();
                        wake_get = g;
                        immediate_done = true;
                        immediate_res = ok();
                    } else if (state->count < state->cap) {
                        state->ring[state->tail].emplace(coro_detail::take_optional(waiter.value));
                        waiter.value.reset();
                        state->tail = (state->tail + 1) % state->cap;
                        ++state->count;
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
                            state->push_put(&waiter);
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
                    if (wake_get != nullptr) {
                        wake_get->resume_now();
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
                    return waiter.closed_flag ? fail(errc::closed) : ok();
                }
                unlink_if_queued();
                return fail(coro_detail::waiter_error(out, tok, waiter.cell.get()));
            }
        };
        return put_awaiter{state_, d, tok, std::move(value)};
    }

    [[nodiscard]] inline auto put(T value, const stop_token& tok = {}) {
        return put_in(deadline::never(), std::move(value), tok);
    }

    [[nodiscard]] inline auto get_in(deadline d, const stop_token& tok = {}) {
        MTHREAD_REQUIRE(state_ != nullptr);
        struct get_awaiter {
            std::shared_ptr<coro_detail::stream_state<T>> state;
            deadline dl;
            stop_token tok;
            coro_detail::stream_waiter<T> waiter{};
            stop_waiter sw{};
            bool sw_reg{false};
            bool maybe_queued{false};
            bool immediate_done{false};
            result<T> immediate_res{fail(errc::misuse)};

            inline get_awaiter(std::shared_ptr<coro_detail::stream_state<T>> st, deadline ddl,
                               stop_token tk)
                : state(std::move(st)), dl(ddl), tok(std::move(tk)) {
                waiter.kind = coro_detail::stream_waiter<T>::kind_t::get;
            }

            inline void unlink_if_queued() noexcept {
                if (maybe_queued) {
                    std::scoped_lock lk(state->mtx);
                    state->unlink_get(&waiter);
                    maybe_queued = false;
                }
            }

            inline ~get_awaiter() noexcept {
                if (sw_reg) {
                    unregister_stop_waiter(tok, sw);
                }
                if (waiter.cell) {
                    (void)waiter.cell->state.try_win(coro_detail::waiter_cancelled);
                    waiter.cell->handle_addr.store(nullptr, std::memory_order_release);
                }
                unlink_if_queued();
            }

            get_awaiter(const get_awaiter&) = delete;
            get_awaiter& operator=(const get_awaiter&) = delete;
            inline get_awaiter(get_awaiter&& o) noexcept
                : state(std::move(o.state)), dl(o.dl), tok(std::move(o.tok)),
                  sw_reg(std::exchange(o.sw_reg, false)), immediate_done(o.immediate_done),
                  immediate_res(std::move(o.immediate_res)) {
                waiter.kind = o.waiter.kind;
                waiter.value = std::move(o.waiter.value);
                waiter.ctx = o.waiter.ctx;
            }
            get_awaiter& operator=(get_awaiter&&) = delete;

            inline void bind_coro_context(const coro_detail::ambient_ctx& ctx) noexcept {
                waiter.ctx = ctx;
            }

            static inline void on_stop(stop_waiter* w) noexcept {
                auto* self = static_cast<get_awaiter*>(w->ctx);
                bool do_resume = false;
                {
                    std::scoped_lock lk(self->state->mtx);
                    if (self->waiter.queued) {
                        self->state->unlink_get(&self->waiter);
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
                    immediate_res = fail(errc::cancelled);
                    return true;
                }
                coro_detail::stream_waiter<T>* wake_put = nullptr;
                {
                    std::scoped_lock lk(state->mtx);
                    if (state->count > 0) {
                        immediate_res = ok(coro_detail::take_optional(state->ring[state->head]));
                        state->ring[state->head].reset();
                        state->head = (state->head + 1) % state->cap;
                        --state->count;
                        if (auto* p = state->pop_live_put()) {
                            state->ring[state->tail].emplace(coro_detail::take_optional(p->value));
                            p->value.reset();
                            state->tail = (state->tail + 1) % state->cap;
                            ++state->count;
                            wake_put = p;
                        }
                        immediate_done = true;
                    } else if (state->closed) {
                        immediate_done = true;
                        immediate_res = fail(errc::closed);
                        return true;
                    } else if (dl.expired()) {
                        immediate_done = true;
                        immediate_res = fail(errc::timed_out);
                        return true;
                    }
                }
                if (wake_put != nullptr) {
                    wake_put->resume_now();
                    return true;
                }
                return immediate_done;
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
                coro_detail::stream_waiter<T>* wake_put = nullptr;
                bool pushed = false;
                bool alloc_failed = false;
                {
                    std::scoped_lock lk(state->mtx);
                    if (state->count > 0) {
                        immediate_res = ok(coro_detail::take_optional(state->ring[state->head]));
                        state->ring[state->head].reset();
                        state->head = (state->head + 1) % state->cap;
                        --state->count;
                        if (auto* p = state->pop_live_put()) {
                            state->ring[state->tail].emplace(coro_detail::take_optional(p->value));
                            p->value.reset();
                            state->tail = (state->tail + 1) % state->cap;
                            ++state->count;
                            wake_put = p;
                        }
                        immediate_done = true;
                    } else if (state->closed) {
                        immediate_done = true;
                        immediate_res = fail(errc::closed);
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
                            state->push_get(&waiter);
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
                    if (wake_put != nullptr) {
                        wake_put->resume_now();
                    }
                    return false;
                }
                if (local_cell && local_cell->state.load() == coro_detail::waiter_waiting) {
                    coro_detail::arm_timer_cell(local_cell, local_dl);
                }
                return true;
            }

            [[nodiscard]] inline result<T> await_resume() noexcept {
                if (sw_reg) {
                    unregister_stop_waiter(tok, sw);
                    sw_reg = false;
                }
                if (immediate_done) {
                    return std::move(immediate_res);
                }
                const auto out = waiter.outcome();
                if (out == coro_detail::waiter_signalled) {
                    maybe_queued = false;
                    if (waiter.closed_flag) {
                        return fail(errc::closed);
                    }
                    return ok(coro_detail::take_optional(waiter.value));
                }
                unlink_if_queued();
                return fail(coro_detail::waiter_error(out, tok, waiter.cell.get()));
            }
        };
        return get_awaiter{state_, d, tok};
    }

    [[nodiscard]] inline auto get(const stop_token& tok = {}) {
        return get_in(deadline::never(), tok);
    }

    inline void close() noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        coro_detail::stream_waiter<T>* cur_put = nullptr;
        coro_detail::stream_waiter<T>* cur_get = nullptr;
        {
            std::scoped_lock lk(state_->mtx);
            if (state_->closed) {
                return;
            }
            state_->closed = true;
            while (auto* p = state_->pop_live_put()) {
                p->closed_flag = 1;
                p->next = cur_put;
                cur_put = p;
            }
            if (state_->count == 0) {
                while (auto* g = state_->pop_live_get()) {
                    g->closed_flag = 1;
                    g->next = cur_get;
                    cur_get = g;
                }
            }
        }
        while (cur_put != nullptr) {
            auto* next = cur_put->next;
            cur_put->next = nullptr;
            cur_put->resume_now();
            cur_put = next;
        }
        while (cur_get != nullptr) {
            auto* next = cur_get->next;
            cur_get->next = nullptr;
            cur_get->resume_now();
            cur_get = next;
        }
    }

    [[nodiscard]] inline bool closed() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        std::scoped_lock lk(state_->mtx);
        return state_->closed;
    }

    [[nodiscard]] inline std::size_t size() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        std::scoped_lock lk(state_->mtx);
        return state_->count;
    }

    [[nodiscard]] inline std::size_t capacity() const noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        return state_->cap;
    }

private:
    std::shared_ptr<coro_detail::stream_state<T>> state_;
};

} // namespace mthread
