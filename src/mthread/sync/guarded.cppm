module;
#include <mthread/macros.hpp>

export module mthread.sync:guarded;

import std;
import mthread.core;
import :lock;

export namespace mthread::sync::detail {

template <typename T> struct is_result : std::false_type {};

template <typename T> struct is_result<result<T>> : std::true_type {};

} // namespace mthread::sync::detail

export namespace mthread {

template <typename T> class guarded {
    struct state {
        mutable lock lk;
        T value;

        template <typename... Args>
        explicit inline state(Args&&... args) : value(std::forward<Args>(args)...) {}
    };

    template <typename Fn>
    static auto invoke_with_guard(result<lock_guard> guard_res, T& val, Fn&& fn) {
        using raw_ret = std::invoke_result_t<Fn, T&>;
        static_assert(!std::is_reference_v<raw_ret>,
                      "guarded::with cannot return a reference into guarded state");
        if constexpr (sync::detail::is_result<raw_ret>::value) {
            if (!guard_res) {
                return raw_ret{std::unexpected{guard_res.error()}};
            }
            return std::invoke(std::forward<Fn>(fn), val);
        } else if constexpr (std::is_void_v<raw_ret>) {
            if (!guard_res) {
                return fail(guard_res.error());
            }
            std::invoke(std::forward<Fn>(fn), val);
            return ok();
        } else {
            using val_t = std::remove_cv_t<raw_ret>;
            if (!guard_res) {
                return result<val_t>{std::unexpected{guard_res.error()}};
            }
            return ok(std::invoke(std::forward<Fn>(fn), val));
        }
    }

public:
    template <typename... Args>
        requires(!std::same_as<std::remove_cvref_t<Args>, guarded> && ...) &&
                std::constructible_from<T, Args...>
    explicit inline guarded(Args&&... args)
        : state_(std::make_unique<state>(std::forward<Args>(args)...)) {}

    inline ~guarded() noexcept = default;

    guarded(const guarded&) = delete;
    guarded& operator=(const guarded&) = delete;

    inline guarded(guarded&&) noexcept = default;
    inline guarded& operator=(guarded&&) noexcept = default;

    template <typename Fn>
        requires std::invocable<Fn, T&>
    inline auto with(Fn&& fn) {
        MTHREAD_REQUIRE(state_ != nullptr);
        using raw_ret = std::invoke_result_t<Fn, T&>;
        static_assert(!std::is_reference_v<raw_ret>,
                      "guarded::with cannot return a reference into guarded state");
        auto guard = state_->lk.hold();
        return std::invoke(std::forward<Fn>(fn), state_->value);
    }

    template <typename Fn>
        requires std::invocable<Fn, T&>
    inline auto with(const stop_token& st, Fn&& fn) {
        MTHREAD_REQUIRE(state_ != nullptr);
        auto guard_res = state_->lk.hold(st);
        return invoke_with_guard(std::move(guard_res), state_->value, std::forward<Fn>(fn));
    }

    template <typename Fn>
        requires std::invocable<Fn, T&>
    inline auto with_in(deadline d, Fn&& fn, const stop_token& st = {}) {
        MTHREAD_REQUIRE(state_ != nullptr);
        auto guard_res = state_->lk.hold_in(d, st);
        return invoke_with_guard(std::move(guard_res), state_->value, std::forward<Fn>(fn));
    }

    [[nodiscard]] inline T load() const
        requires std::copy_constructible<T>
    {
        MTHREAD_REQUIRE(state_ != nullptr);
        auto guard = state_->lk.hold();
        return state_->value;
    }

    inline void store(T value) {
        MTHREAD_REQUIRE(state_ != nullptr);
        auto guard = state_->lk.hold();
        state_->value = std::move(value);
    }

private:
    std::unique_ptr<state> state_;
};

} // namespace mthread
