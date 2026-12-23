module;
#include <mthread/macros.hpp>

export module mthread.core:concepts;

import std;
import :intrusive;
import :result;
import :stop_token;

export namespace mthread {

template <typename Token>
concept stop_token_like =
    std::copy_constructible<std::remove_cvref_t<Token>> &&
    std::equality_comparable<std::remove_cvref_t<Token>> &&
    requires(const std::remove_cvref_t<Token>& tok) {
        { tok.stop_requested() } noexcept -> std::same_as<bool>;
        { tok.stop_possible() } noexcept -> std::same_as<bool>;
        typename stop_callback_for_t<Token, core::detail::noop_callback>;
    } &&
    std::constructible_from<stop_callback_for_t<Token, core::detail::noop_callback>, Token,
                            core::detail::noop_callback>;

struct empty_env {};
struct operation_state_t {};
struct receiver_t {};
struct sender_t {};
struct scheduler_t {};

struct get_env_fn {
    template <typename T>
        requires requires(const T& obj) {
            { obj.get_env() } noexcept;
        }
    constexpr auto operator()(const T& obj) const noexcept {
        return obj.get_env();
    }

    template <typename T> constexpr empty_env operator()(const T&) const noexcept { return {}; }
};
inline constexpr get_env_fn get_env{};

struct start_fn {
    template <typename Op>
        requires requires(Op& op) {
            { op.start() } noexcept;
        }
    constexpr void operator()(Op& op) const noexcept {
        op.start();
    }
};
inline constexpr start_fn start{};

struct set_value_fn {
    template <typename R, typename... Args>
        requires requires(R&& r, Args&&... args) {
            { std::forward<R>(r).set_value(std::forward<Args>(args)...) } noexcept;
        }
    constexpr void operator()(R&& r, Args&&... args) const noexcept {
        std::forward<R>(r).set_value(std::forward<Args>(args)...);
    }
};
inline constexpr set_value_fn set_value{};

struct set_error_fn {
    template <typename R>
        requires requires(R&& r, error err) {
            { std::forward<R>(r).set_error(err) } noexcept;
        }
    constexpr void operator()(R&& r, error err) const noexcept {
        std::forward<R>(r).set_error(err);
    }
};
inline constexpr set_error_fn set_error{};

struct set_stopped_fn {
    template <typename R>
        requires requires(R&& r) {
            { std::forward<R>(r).set_stopped() } noexcept;
        }
    constexpr void operator()(R&& r) const noexcept {
        std::forward<R>(r).set_stopped();
    }
};
inline constexpr set_stopped_fn set_stopped{};

struct connect_fn {
    template <typename S, typename R>
        requires requires(S&& s, R&& r) { std::forward<S>(s).connect(std::forward<R>(r)); }
    constexpr auto operator()(S&& s, R&& r) const {
        return std::forward<S>(s).connect(std::forward<R>(r));
    }
};
inline constexpr connect_fn connect{};

struct schedule_fn {
    template <typename Sched>
        requires requires(Sched&& sched) { std::forward<Sched>(sched).schedule(); }
    constexpr auto operator()(Sched&& sched) const {
        return std::forward<Sched>(sched).schedule();
    }
};
inline constexpr schedule_fn schedule{};

template <typename Op>
concept operation_state = std::is_object_v<Op> && std::destructible<Op> && requires(Op& op) {
    { start(op) } noexcept;
};

template <typename R>
concept receiver =
    std::derived_from<typename std::remove_cvref_t<R>::receiver_concept, receiver_t> &&
    std::move_constructible<std::remove_cvref_t<R>> &&
    requires(std::remove_cvref_t<R>&& r, error err) {
        { set_error(std::move(r), err) } noexcept;
        { set_stopped(std::move(r)) } noexcept;
    };

template <typename R, typename... Values>
concept receiver_of = receiver<R> && requires(std::remove_cvref_t<R>&& r, Values&&... vals) {
    { set_value(std::move(r), std::forward<Values>(vals)...) } noexcept;
};

template <typename S>
concept sender = std::derived_from<typename std::remove_cvref_t<S>::sender_concept, sender_t> &&
                 std::move_constructible<std::remove_cvref_t<S>>;

template <typename S, typename R>
concept sender_to = sender<S> && receiver<R> && requires(S&& s, R&& r) {
    { connect(std::forward<S>(s), std::forward<R>(r)) } -> operation_state;
};

template <typename Sched>
concept scheduler =
    std::derived_from<typename std::remove_cvref_t<Sched>::scheduler_concept, scheduler_t> &&
    std::copy_constructible<std::remove_cvref_t<Sched>> &&
    std::equality_comparable<std::remove_cvref_t<Sched>> && requires(Sched&& sched) {
        { schedule(std::forward<Sched>(sched)) } -> sender;
    };

template <typename A>
concept awaiter = requires(A& a, std::coroutine_handle<> h) {
    { a.await_ready() } -> std::convertible_to<bool>;
    a.await_suspend(h);
    a.await_resume();
};

template <typename T>
concept awaitable = awaiter<T> || requires(T&& t) {
    { std::forward<T>(t).operator co_await() } -> awaiter;
} || requires(T&& t) {
    { operator co_await(std::forward<T>(t)) } -> awaiter;
};

template <typename S>
concept async_stream = requires(S& stream) {
    typename std::remove_cvref_t<S>::value_type;
    { stream.next() } -> awaitable;
};

} // namespace mthread
