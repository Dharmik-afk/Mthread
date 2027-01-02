module;
#include <mthread/macros.hpp>

export module mthread.coro:combinators;

import std;
import mthread.core;
import mthread.exec;
import :co_task;
import :strand;

namespace mthread::coro_detail {

template <typename T> struct slot_value {
    using type = T;
};

template <> struct slot_value<void> {
    using type = std::monostate;
};

template <typename T> using slot_value_t = typename slot_value<T>::type;

template <typename T> struct is_co_task : std::false_type {};
template <typename T> struct is_co_task<co_task<T>> : std::true_type {};

template <typename T> struct co_task_value;
template <typename T> struct co_task_value<co_task<T>> {
    using type = T;
};

template <typename T> struct is_mthread_result_c : std::false_type {};
template <typename T> struct is_mthread_result_c<result<T>> : std::true_type {};

template <typename T> struct unwrap_result_c {
    using type = T;
};
template <typename T> struct unwrap_result_c<result<T>> {
    using type = T;
};

template <typename... Ts> struct when_all_result {
    using type = std::tuple<slot_value_t<Ts>...>;
};

template <typename... Ts>
    requires(std::is_void_v<Ts> && ...)
struct when_all_result<Ts...> {
    using type = void;
};

template <typename... Ts> struct when_all_state {
    std::mutex mtx;
    // +1 launch sentinel prevents synchronous resumption while await_suspend is still launching.
    std::size_t remaining{sizeof...(Ts) + 1};
    stop_source local_stop;
    error first_error{};
    std::tuple<std::optional<slot_value_t<Ts>>...> values{};
    std::coroutine_handle<> caller{};
    ambient_ctx ctx{};

    explicit inline when_all_state(stop_source ls) noexcept : local_stop(std::move(ls)) {}

    inline void finish_slot(std::size_t idx, error err) noexcept {
        bool all_done = false;
        bool trigger_stop = false;
        {
            std::scoped_lock lk(mtx);
            (void)idx;
            if (err.is_error() && !first_error.is_error()) {
                first_error = err;
                trigger_stop = true;
            }
            MTHREAD_REQUIRE(remaining > 0);
            --remaining;
            if (remaining == 0) {
                all_done = true;
            }
        }
        if (trigger_stop) {
            (void)local_stop.request_stop();
        }
        if (all_done) {
            resume_with_scheduler(caller, ctx);
        }
    }

    [[nodiscard]] inline bool finish_launch() noexcept {
        std::scoped_lock lk(mtx);
        MTHREAD_REQUIRE(remaining > 0);
        --remaining;
        return remaining == 0;
    }
};

template <typename T, typename State> struct when_all_driver {
    State* state{nullptr};
    std::size_t index{0};
    typename co_task<T>::handle_type handle{nullptr};

    static inline void on_complete(void* raw) noexcept {
        auto* self = static_cast<when_all_driver*>(raw);
        auto* st = self->state;
        const std::size_t idx = self->index;
        auto h = std::exchange(self->handle, nullptr);
        error err{};
        if (h) {
            if (!h.promise().outcome) {
                err = h.promise().outcome.error();
            } else {
                store_value<T>(*st, idx, std::move(h.promise().outcome));
            }
            h.destroy();
        }
        st->finish_slot(idx, err);
    }

    static inline void start_thunk(void* raw, bool dropped) noexcept {
        auto* self = static_cast<when_all_driver*>(raw);
        if (dropped) {
            auto* st = self->state;
            const std::size_t idx = self->index;
            auto h = std::exchange(self->handle, nullptr);
            if (h) {
                h.destroy();
            }
            st->finish_slot(idx, errc::cancelled);
            return;
        }
        self->handle.resume();
    }

    template <typename U, std::size_t... Is>
    static inline void store_impl(State& st, std::size_t idx, result<U>&& res,
                                  std::index_sequence<Is...>) noexcept {
        auto assign = [&]<std::size_t I>() noexcept {
            if (idx == I) {
                using elem_t = std::tuple_element_t<I, decltype(st.values)>;
                if constexpr (std::is_void_v<U>) {
                    if constexpr (std::same_as<elem_t, std::optional<std::monostate>>) {
                        std::get<I>(st.values).emplace(std::monostate{});
                    }
                } else {
                    if constexpr (std::same_as<elem_t, std::optional<U>>) {
                        std::get<I>(st.values).emplace(std::move(*res));
                    }
                }
            }
        };
        (assign.template operator()<Is>(), ...);
    }

    template <typename U>
    static inline void store_value(State& st, std::size_t idx, result<U>&& res) noexcept {
        constexpr std::size_t N = std::tuple_size_v<decltype(st.values)>;
        std::scoped_lock lk(st.mtx);
        store_impl(st, idx, std::move(res), std::make_index_sequence<N>{});
    }
};

template <typename... Ts> struct when_any_state {
    std::mutex mtx;
    // +1 launch sentinel prevents synchronous resumption while await_suspend is still launching.
    std::size_t remaining{sizeof...(Ts) + 1};
    bool has_winner{false};
    std::size_t winner_index{0};
    error winner_error{};
    std::optional<std::variant<slot_value_t<Ts>...>> winner_value{};
    stop_source local_stop;
    std::coroutine_handle<> caller{};
    ambient_ctx ctx{};

    explicit inline when_any_state(stop_source ls) noexcept : local_stop(std::move(ls)) {}

    template <std::size_t I, typename T> inline void finish_slot(result<T>&& res) noexcept {
        bool all_done = false;
        bool trigger_stop = false;
        {
            std::scoped_lock lk(mtx);
            if (!has_winner) {
                has_winner = true;
                winner_index = I;
                trigger_stop = true;
                if (!res) {
                    winner_error = res.error();
                } else if constexpr (std::is_void_v<T>) {
                    winner_value.emplace(std::in_place_index<I>, std::monostate{});
                } else {
                    winner_value.emplace(std::in_place_index<I>, std::move(*res));
                }
            }
            MTHREAD_REQUIRE(remaining > 0);
            --remaining;
            if (remaining == 0) {
                all_done = true;
            }
        }
        if (trigger_stop) {
            (void)local_stop.request_stop();
        }
        if (all_done) {
            resume_with_scheduler(caller, ctx);
        }
    }

    [[nodiscard]] inline bool finish_launch() noexcept {
        std::scoped_lock lk(mtx);
        MTHREAD_REQUIRE(remaining > 0);
        --remaining;
        return remaining == 0;
    }
};

template <std::size_t I, typename T, typename State> struct when_any_driver {
    State* state{nullptr};
    typename co_task<T>::handle_type handle{nullptr};

    static inline void on_complete(void* raw) noexcept {
        auto* self = static_cast<when_any_driver*>(raw);
        auto* st = self->state;
        auto h = std::exchange(self->handle, nullptr);
        result<T> res = fail(errc::cancelled);
        if (h) {
            res = std::move(h.promise().outcome);
            h.destroy();
        }
        st->template finish_slot<I, T>(std::move(res));
    }

    static inline void start_thunk(void* raw, bool dropped) noexcept {
        auto* self = static_cast<when_any_driver*>(raw);
        if (dropped) {
            auto* st = self->state;
            auto h = std::exchange(self->handle, nullptr);
            if (h) {
                h.destroy();
            }
            st->template finish_slot<I, T>(fail(errc::cancelled));
            return;
        }
        self->handle.resume();
    }
};

template <typename... Ts, std::size_t... Is>
[[nodiscard]] co_task<typename when_all_result<Ts...>::type>
when_all_impl(std::tuple<co_task<Ts>...> tasks, stop_token caller_tok, stop_source local_stop,
              std::index_sequence<Is...>) {
    using out_t = typename when_all_result<Ts...>::type;
    auto ambient = co_await this_coro::stop_token();

    struct all_awaiter {
        std::tuple<co_task<Ts>...> tasks;
        stop_token caller_tok;
        stop_token ambient_tok;
        when_all_state<Ts...> state;
        std::tuple<when_all_driver<Ts, when_all_state<Ts...>>...> drivers{};

        inline all_awaiter(std::tuple<co_task<Ts>...> t, stop_token ct, stop_token at,
                           stop_source ls) noexcept
            : tasks(std::move(t)), caller_tok(std::move(ct)), ambient_tok(std::move(at)),
              state(std::move(ls)) {}

        inline void bind_coro_context(const ambient_ctx& ctx) noexcept { state.ctx = ctx; }

        [[nodiscard]] inline bool await_ready() const noexcept { return false; }

        [[nodiscard]] inline bool await_suspend(std::coroutine_handle<> h) noexcept {
            state.caller = h;
            if (caller_tok.valid()) {
                state.local_stop.link(caller_tok);
            }
            if (ambient_tok.valid()) {
                state.local_stop.link(ambient_tok);
            }
            auto launch = [&]<std::size_t I>() noexcept {
                using T = std::tuple_element_t<I, std::tuple<Ts...>>;
                auto& t = std::get<I>(tasks);
                auto& drv = std::get<I>(drivers);
                drv.state = &state;
                drv.index = I;
                if (t.allocation_failed()) {
                    state.finish_slot(I, errc::resource_exhausted);
                    return;
                }
                auto ch = t.release_handle();
                if (!ch) {
                    state.finish_slot(I, errc::misuse);
                    return;
                }
                auto& p = ch.promise();
                p.ctx.tok = state.local_stop.token();
                p.ctx.sched = state.ctx.sched;
                p.ctx.prio = state.ctx.prio;
                p.on_complete = &when_all_driver<T, when_all_state<Ts...>>::on_complete;
                p.on_complete_arg = &drv;
                drv.handle = ch;
                if (state.ctx.sched.valid()) {
                    auto r = state.ctx.sched.post(
                        state.ctx.prio, &when_all_driver<T, when_all_state<Ts...>>::start_thunk,
                        &drv);
                    if (!r) {
                        when_all_driver<T, when_all_state<Ts...>>::start_thunk(&drv, false);
                    }
                } else {
                    when_all_driver<T, when_all_state<Ts...>>::start_thunk(&drv, false);
                }
            };
            (launch.template operator()<Is>(), ...);
            return !state.finish_launch();
        }

        [[nodiscard]] inline result<out_t> await_resume() noexcept {
            if (state.first_error.is_error()) {
                return fail(state.first_error);
            }
            if constexpr (std::is_void_v<out_t>) {
                return ok();
            } else {
                auto take_slot = [](auto& opt) noexcept {
                    if (!opt.has_value()) {
                        std::abort();
                    }
                    return std::move(*opt);
                };
                return ok(
                    std::tuple<slot_value_t<Ts>...>{take_slot(std::get<Is>(state.values))...});
            }
        }
    };

    co_return co_await all_awaiter{
        std::move(tasks),
        std::move(caller_tok),
        std::move(ambient),
        std::move(local_stop),
    };
}

template <typename... Ts, std::size_t... Is>
[[nodiscard]] co_task<std::pair<std::size_t, std::variant<slot_value_t<Ts>...>>>
when_any_impl(std::tuple<co_task<Ts>...> tasks, stop_token caller_tok, stop_source local_stop,
              std::index_sequence<Is...>) {
    using var_t = std::variant<slot_value_t<Ts>...>;
    using out_t = std::pair<std::size_t, var_t>;
    auto ambient = co_await this_coro::stop_token();

    struct any_awaiter {
        std::tuple<co_task<Ts>...> tasks;
        stop_token caller_tok;
        stop_token ambient_tok;
        when_any_state<Ts...> state;
        std::tuple<when_any_driver<Is, Ts, when_any_state<Ts...>>...> drivers{};

        inline any_awaiter(std::tuple<co_task<Ts>...> t, stop_token ct, stop_token at,
                           stop_source ls) noexcept
            : tasks(std::move(t)), caller_tok(std::move(ct)), ambient_tok(std::move(at)),
              state(std::move(ls)) {}

        inline void bind_coro_context(const ambient_ctx& ctx) noexcept { state.ctx = ctx; }

        [[nodiscard]] inline bool await_ready() const noexcept { return false; }

        [[nodiscard]] inline bool await_suspend(std::coroutine_handle<> h) noexcept {
            state.caller = h;
            if (caller_tok.valid()) {
                state.local_stop.link(caller_tok);
            }
            if (ambient_tok.valid()) {
                state.local_stop.link(ambient_tok);
            }
            auto launch = [&]<std::size_t I>() noexcept {
                using T = std::tuple_element_t<I, std::tuple<Ts...>>;
                auto& t = std::get<I>(tasks);
                auto& drv = std::get<I>(drivers);
                drv.state = &state;
                if (t.allocation_failed()) {
                    state.template finish_slot<I, T>(fail(errc::resource_exhausted));
                    return;
                }
                auto ch = t.release_handle();
                if (!ch) {
                    state.template finish_slot<I, T>(fail(errc::misuse));
                    return;
                }
                auto& p = ch.promise();
                p.ctx.tok = state.local_stop.token();
                p.ctx.sched = state.ctx.sched;
                p.ctx.prio = state.ctx.prio;
                p.on_complete = &when_any_driver<I, T, when_any_state<Ts...>>::on_complete;
                p.on_complete_arg = &drv;
                drv.handle = ch;
                if (state.ctx.sched.valid()) {
                    auto r = state.ctx.sched.post(
                        state.ctx.prio, &when_any_driver<I, T, when_any_state<Ts...>>::start_thunk,
                        &drv);
                    if (!r) {
                        when_any_driver<I, T, when_any_state<Ts...>>::start_thunk(&drv, false);
                    }
                } else {
                    when_any_driver<I, T, when_any_state<Ts...>>::start_thunk(&drv, false);
                }
            };
            (launch.template operator()<Is>(), ...);
            return !state.finish_launch();
        }

        [[nodiscard]] inline result<out_t> await_resume() noexcept {
            if (state.winner_error.is_error()) {
                return fail(state.winner_error);
            }
            if (!state.winner_value.has_value()) {
                return fail(errc::misuse);
            }
            return ok(out_t{state.winner_index, std::move(*state.winner_value)});
        }
    };

    co_return co_await any_awaiter{
        std::move(tasks),
        std::move(caller_tok),
        std::move(ambient),
        std::move(local_stop),
    };
}

template <typename T, typename Fn> struct then_invoke_meta {
    using raw_ret = std::invoke_result_t<std::decay_t<Fn>, T&&>;
};

template <typename Fn> struct then_invoke_meta<void, Fn> {
    using raw_ret = std::invoke_result_t<std::decay_t<Fn>>;
};

} // namespace mthread::coro_detail

export namespace mthread {

// Decision #5: all combinators return lazy co_task<...>, consume move-only handles, accept a
// trailing stop_token, and yield result<...>.

template <typename T, typename Fn>
    requires(std::is_void_v<T> ? std::invocable<std::decay_t<Fn>>
                               : std::invocable<std::decay_t<Fn>, T &&>)
[[nodiscard]] auto then(co_task<T> task, Fn&& fn, const stop_token& tok = {}) {
    using raw_ret = typename coro_detail::then_invoke_meta<T, Fn>::raw_ret;
    static_assert(!std::is_reference_v<raw_ret>,
                  "mthread::then callable cannot return a reference; return by value");
    using R = std::remove_cv_t<typename coro_detail::unwrap_result_c<raw_ret>::type>;

    auto body = [](co_task<T> inner, std::decay_t<Fn> f, stop_token tk) -> co_task<R> {
        if (tk.requested()) {
            co_return fail(errc::cancelled);
        }
        auto res = co_await std::move(inner);
        if (!res) {
            co_return fail(res.error());
        }
        if (tk.requested()) {
            co_return fail(errc::cancelled);
        }
        if constexpr (std::is_void_v<T>) {
            if constexpr (coro_detail::is_mthread_result_c<raw_ret>::value) {
                co_return std::invoke(std::move(f));
            } else if constexpr (std::is_void_v<R>) {
                std::invoke(std::move(f));
                co_return ok();
            } else {
                co_return ok(std::invoke(std::move(f)));
            }
        } else {
            if constexpr (coro_detail::is_mthread_result_c<raw_ret>::value) {
                co_return std::invoke(std::move(f), std::move(*res));
            } else if constexpr (std::is_void_v<R>) {
                std::invoke(std::move(f), std::move(*res));
                co_return ok();
            } else {
                co_return ok(std::invoke(std::move(f), std::move(*res)));
            }
        }
    };
    return body(std::move(task), std::decay_t<Fn>(std::forward<Fn>(fn)), tok);
}

template <typename T>
[[nodiscard]] co_task<T> transfer(co_task<T> task, coro_scheduler target, stop_token tok = {}) {
    struct hop_awaiter {
        coro_scheduler sched;
        std::coroutine_handle<> handle{};
        bool dropped{false};

        static inline void thunk(void* arg, bool was_dropped) noexcept {
            auto* self = static_cast<hop_awaiter*>(arg);
            self->dropped = was_dropped;
            if (self->handle) {
                self->handle.resume();
            }
        }

        [[nodiscard]] inline bool await_ready() const noexcept {
            return !sched.valid() || sched.in_this_scheduler();
        }

        [[nodiscard]] inline bool await_suspend(std::coroutine_handle<> h) noexcept {
            handle = h;
            return sched.post(priority::normal, &thunk, this).has_value();
        }

        [[nodiscard]] inline bool await_resume() const noexcept { return !dropped; }
    };

    if (tok.requested()) {
        co_return fail(errc::cancelled);
    }
    auto res = co_await std::move(task);
    if (!co_await hop_awaiter{.sched = target}) {
        co_return fail(errc::cancelled);
    }
    if (tok.requested() && res.has_value()) {
        co_return fail(errc::cancelled);
    }
    co_return res;
}

template <typename T>
[[nodiscard]] co_task<T> transfer(co_task<T> task, worker_pool& pool, stop_token tok = {}) {
    return transfer(std::move(task), coro_scheduler::from_pool(pool), std::move(tok));
}

template <typename T>
[[nodiscard]] co_task<T> transfer(co_task<T> task, strand& target, stop_token tok = {}) {
    struct strand_hop_awaiter {
        struct owner_node : coro_detail::strand_node {
            strand_hop_awaiter* owner{nullptr};
        };

        std::shared_ptr<coro_detail::strand_state> state;
        owner_node node{};
        std::coroutine_handle<> caller{};
        bool dropped{false};

        static inline void resume_node(coro_detail::strand_node* self, bool was_dropped) noexcept {
            auto* n = static_cast<owner_node*>(self);
            n->owner->dropped = was_dropped;
            auto h = n->owner->caller;
            if (h) {
                h.resume();
            }
        }

        [[nodiscard]] inline bool await_ready() const noexcept { return false; }

        inline void await_suspend(std::coroutine_handle<> h) noexcept {
            caller = h;
            node.owner = this;
            node.invoke = &resume_node;
            state->enqueue(&node, true);
        }

        [[nodiscard]] inline bool await_resume() const noexcept { return !dropped; }
    };

    // Capture shared_ptr<strand_state> (never raw strand*) so lazy transfer stays valid even if
    // `target` is moved or destroyed before the returned co_task is awaited.
    auto body = [](co_task<T> inner, std::shared_ptr<coro_detail::strand_state> st,
                   stop_token tk) -> co_task<T> {
        if (tk.requested()) {
            co_return fail(errc::cancelled);
        }
        auto res = co_await std::move(inner);
        if (!co_await strand_hop_awaiter{.state = std::move(st)}) {
            co_return fail(errc::cancelled);
        }
        if (tk.requested() && res.has_value()) {
            co_return fail(errc::cancelled);
        }
        co_return res;
    };
    return body(std::move(task), strand_state_of(target), std::move(tok));
}

template <typename... Ts>
    requires(sizeof...(Ts) >= 1)
[[nodiscard]] auto when_all(co_task<Ts>... tasks) {
    return coro_detail::when_all_impl(std::tuple<co_task<Ts>...>{std::move(tasks)...}, stop_token{},
                                      stop_source{}, std::make_index_sequence<sizeof...(Ts)>{});
}

template <typename... Ts>
    requires(sizeof...(Ts) >= 1)
[[nodiscard]] auto when_all(const stop_token& tok, co_task<Ts>... tasks) {
    return coro_detail::when_all_impl(std::tuple<co_task<Ts>...>{std::move(tasks)...}, tok,
                                      stop_source{}, std::make_index_sequence<sizeof...(Ts)>{});
}

template <typename... Ts>
    requires(sizeof...(Ts) >= 1)
[[nodiscard]] auto when_any(co_task<Ts>... tasks) {
    return coro_detail::when_any_impl(std::tuple<co_task<Ts>...>{std::move(tasks)...}, stop_token{},
                                      stop_source{}, std::make_index_sequence<sizeof...(Ts)>{});
}

template <typename... Ts>
    requires(sizeof...(Ts) >= 1)
[[nodiscard]] auto when_any(const stop_token& tok, co_task<Ts>... tasks) {
    return coro_detail::when_any_impl(std::tuple<co_task<Ts>...>{std::move(tasks)...}, tok,
                                      stop_source{}, std::make_index_sequence<sizeof...(Ts)>{});
}

} // namespace mthread
