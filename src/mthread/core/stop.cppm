module;
#include <mthread/macros.hpp>

export module mthread.core:stop;

import std;
import mthread.fn;
import :time;
import :result;

namespace mthread::core {

struct stop_state;

[[nodiscard]] MTHREAD_CORE_API std::uint64_t
register_stop_callback(const std::shared_ptr<stop_state>& state, fn::unique_fn<void() noexcept> fn);

} // namespace mthread::core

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

    inline stop_hook(std::shared_ptr<core::stop_state> state, std::uint64_t id) noexcept
        : state_(std::move(state)), id_(id) {}

    std::shared_ptr<core::stop_state> state_;
    std::uint64_t id_{0};
};

class stop_token {
public:
    inline stop_token() noexcept = default;

    [[nodiscard]] MTHREAD_CORE_API bool requested() const noexcept;
    [[nodiscard]] MTHREAD_CORE_API bool sleep(deadline d) const noexcept;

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
        const auto id = core::register_stop_callback(
            state_, fn::unique_fn<void() noexcept>{std::forward<Fn>(fn)});
        if (id == 0) {
            return {};
        }
        return stop_hook{state_, id};
    }

    [[nodiscard]] inline bool valid() const noexcept { return state_ != nullptr; }

    friend inline bool operator==(const stop_token&, const stop_token&) noexcept = default;

private:
    friend class stop_source;

    explicit inline stop_token(std::shared_ptr<core::stop_state> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<core::stop_state> state_;
};

class stop_source {
public:
    MTHREAD_CORE_API stop_source();

    [[nodiscard]] inline stop_token token() const noexcept { return stop_token{state_}; }
    MTHREAD_CORE_API bool request_stop() noexcept;
    [[nodiscard]] MTHREAD_CORE_API bool stop_requested() const noexcept;

private:
    std::shared_ptr<core::stop_state> state_;
};

} // namespace mthread
