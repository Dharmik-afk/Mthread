module;
#include <mthread/macros.hpp>

export module mthread.core:stop;

import std;
import :time;
import :result;
import :unique_fn;

export namespace mthread::core::detail {

struct stop_state;

[[nodiscard]] MTHREAD_CORE_API std::uint64_t
register_stop_callback(const std::shared_ptr<stop_state>& state, unique_fn<void() noexcept> fn);

} // namespace mthread::core::detail

export namespace mthread {

class stop_token;
class stop_source;

class [[nodiscard]] stop_hook {
public:
    inline stop_hook() noexcept = default;
    inline ~stop_hook() noexcept { remove(); }

    stop_hook(const stop_hook&) = delete;
    stop_hook& operator=(const stop_hook&) = delete;

    inline stop_hook(stop_hook&& other) noexcept
        : state_(std::move(other.state_)), id_(std::exchange(other.id_, 0)) {}

    inline stop_hook& operator=(stop_hook&& other) noexcept {
        if (this != &other) {
            remove();
            state_ = std::move(other.state_);
            id_ = std::exchange(other.id_, 0);
        }
        return *this;
    }

    [[nodiscard]] inline bool valid() const noexcept { return state_ != nullptr && id_ != 0; }

    MTHREAD_CORE_API void remove() noexcept;

private:
    friend class stop_token;

    inline stop_hook(std::shared_ptr<core::detail::stop_state> state, std::uint64_t id) noexcept
        : state_(std::move(state)), id_(id) {}

    std::shared_ptr<core::detail::stop_state> state_;
    std::uint64_t id_{0};
};

class stop_token {
public:
    inline stop_token() noexcept = default;

    [[nodiscard]] MTHREAD_CORE_API bool requested() const noexcept;

    // Returns true after the full duration, false if stopped early.
    template <typename Rep, typename Period>
    [[nodiscard]] inline bool sleep(std::chrono::duration<Rep, Period> dur) const noexcept {
        if (dur <= std::chrono::duration<Rep, Period>::zero()) {
            return !requested();
        }
        constexpr auto max_ns = duration::max();
        const auto max_in_rep =
            std::chrono::duration_cast<std::chrono::duration<Rep, Period>>(max_ns);
        if (dur >= max_in_rep) {
            return sleep_ns(max_ns);
        }
        return sleep_ns(std::chrono::duration_cast<duration>(dur));
    }

    [[nodiscard]] inline result<void> check() const noexcept {
        if (requested()) {
            return fail(errc::cancelled);
        }
        return ok();
    }

    // Calls `fn` once on stop, or immediately if already requested.
    // `fn` must be short and noexcept.
    template <typename Fn>
        requires std::is_nothrow_invocable_v<std::decay_t<Fn>&> &&
                 std::constructible_from<std::decay_t<Fn>, Fn>
    [[nodiscard]] stop_hook on_request(Fn&& fn) const {
        if (!state_) {
            return {};
        }
        const auto id = core::detail::register_stop_callback(
            state_, core::detail::unique_fn<void() noexcept>{std::forward<Fn>(fn)});
        if (id == 0) {
            return {};
        }
        return stop_hook{state_, id};
    }

    [[nodiscard]] inline bool valid() const noexcept { return state_ != nullptr; }

    friend inline bool operator==(const stop_token&, const stop_token&) noexcept = default;

private:
    friend class stop_source;

    explicit inline stop_token(std::shared_ptr<core::detail::stop_state> state) noexcept
        : state_(std::move(state)) {}

    [[nodiscard]] MTHREAD_CORE_API bool sleep_ns(duration dur) const noexcept;

    std::shared_ptr<core::detail::stop_state> state_;
};

class stop_source {
public:
    MTHREAD_CORE_API stop_source();

    [[nodiscard]] inline stop_token token() const noexcept { return stop_token{state_}; }
    MTHREAD_CORE_API void request_stop() const noexcept;
    [[nodiscard]] MTHREAD_CORE_API bool requested() const noexcept;

private:
    std::shared_ptr<core::detail::stop_state> state_;
};

// Optional blocking parameters accepted by every blocking call.
struct wait_options {
    std::optional<duration> timeout{};
    stop_token stop{};
};

} // namespace mthread

export namespace mthread::core::detail {

// Registers a stop hook BEFORE locking `mtx` so lock ordering is always:
// hook construction -> mtx lock -> cv wait -> mtx unlock -> hook destruction.
[[nodiscard]] MTHREAD_CORE_API stop_hook make_wakeup_hook(const stop_token& stop, std::mutex& mtx,
                                                          std::condition_variable& cv);

template <typename Pred>
[[nodiscard]] inline result<void> wait_with_options(std::unique_lock<std::mutex>& lk,
                                                    std::condition_variable& cv,
                                                    const wait_options& opts, Pred&& pred) {
    auto combined = [&] { return pred() || opts.stop.requested(); };
    if (opts.timeout) {
        const auto deadline = saturating_deadline(clock::now(), *opts.timeout);
        while (!combined()) {
            const auto now = clock::now();
            if (now >= deadline) {
                break;
            }
            const auto slice = std::min(deadline - now, duration{std::chrono::hours{24}});
            (void)cv.wait_until(lk, now + slice, combined);
        }
    } else {
        cv.wait(lk, combined);
    }
    if (pred()) {
        return ok();
    }
    if (opts.stop.requested()) {
        return fail(errc::cancelled);
    }
    return fail(errc::timed_out);
}

} // namespace mthread::core::detail
