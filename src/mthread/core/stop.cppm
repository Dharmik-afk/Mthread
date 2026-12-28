module;
#include <mthread/macros.hpp>

export module mthread.core:stop;

import std;
import mthread.fn;
import :time;
import :result;

namespace mthread::core {

struct stop_state;

[[nodiscard]] MTHREAD_CORE_API stop_state* make_stop_state();
MTHREAD_CORE_API void retain_stop_state(stop_state* state) noexcept;
MTHREAD_CORE_API void release_stop_state(stop_state* state) noexcept;
[[nodiscard]] MTHREAD_CORE_API std::uint64_t
register_stop_callback(stop_state* state, fn::unique_fn<void() noexcept> fn);

// Intrusive refcounted owner for stop_state (avoids libc++ __release_weak TSan blind spots).
class stop_state_ptr {
public:
    inline stop_state_ptr() noexcept = default;
    inline explicit stop_state_ptr(stop_state* ptr) noexcept : ptr_(ptr) {}
    inline ~stop_state_ptr() noexcept { reset(); }

    inline stop_state_ptr(const stop_state_ptr& other) noexcept : ptr_(other.ptr_) {
        if (ptr_ != nullptr) {
            retain_stop_state(ptr_);
        }
    }

    inline stop_state_ptr& operator=(const stop_state_ptr& other) noexcept {
        if (this != &other) {
            stop_state_ptr copy{other};
            std::swap(ptr_, copy.ptr_);
        }
        return *this;
    }

    inline stop_state_ptr(stop_state_ptr&& other) noexcept
        : ptr_(std::exchange(other.ptr_, nullptr)) {}

    inline stop_state_ptr& operator=(stop_state_ptr&& other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = std::exchange(other.ptr_, nullptr);
        }
        return *this;
    }

    inline void reset() noexcept {
        if (ptr_ != nullptr) {
            release_stop_state(std::exchange(ptr_, nullptr));
        }
    }

    [[nodiscard]] inline stop_state* get() const noexcept { return ptr_; }
    [[nodiscard]] inline explicit operator bool() const noexcept { return ptr_ != nullptr; }

    friend inline bool operator==(const stop_state_ptr&, const stop_state_ptr&) noexcept = default;

private:
    stop_state* ptr_{nullptr};
};

} // namespace mthread::core

export namespace mthread {

class stop_token;
class stop_source;

// Intrusive zero-allocation cancellation waiter node for awaiter/coroutine frames.
// Must remain alive and belong to at most one stop_token until unregistered or fired.
struct stop_waiter {
    using callback_t = void (*)(stop_waiter*) noexcept;

    callback_t callback{nullptr};
    void* ctx{nullptr};
    stop_waiter* prev{nullptr};
    stop_waiter* next{nullptr};
    bool registered{false};

    inline stop_waiter() noexcept = default;
    stop_waiter(const stop_waiter&) = delete;
    stop_waiter& operator=(const stop_waiter&) = delete;
    stop_waiter(stop_waiter&&) = delete;
    stop_waiter& operator=(stop_waiter&&) = delete;
};

// Returns true if queued on tok's stop_state.
// If tok is invalid OR stop is already requested, does NOTHING (never invokes
// node.callback synchronously) and returns false so await_suspend can return false
// without re-entrancy or double-resumption hazards.
[[nodiscard]] MTHREAD_CORE_API bool register_stop_waiter(const stop_token& tok,
                                                         stop_waiter& node) noexcept;

// Unlinks node under stop_state::mtx; if node.callback is currently running on another
// thread, waits until it returns (identical guarantee to stop_hook::remove()).
MTHREAD_CORE_API void unregister_stop_waiter(const stop_token& tok, stop_waiter& node) noexcept;

// Movable RAII registration for a stop callback.
// Declare `stop_hook` AFTER any state referenced by its callback (so reverse member destruction
// unregisters and waits for in-flight execution before that state is destroyed), or call
// `remove()` explicitly before destroying referenced state.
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

    [[nodiscard]] inline bool valid() const noexcept {
        return static_cast<bool>(state_) && id_ != 0;
    }

    MTHREAD_CORE_API void remove() noexcept;

private:
    friend class stop_token;

    inline stop_hook(core::stop_state_ptr state, std::uint64_t id) noexcept
        : state_(std::move(state)), id_(id) {}

    core::stop_state_ptr state_;
    std::uint64_t id_{0};
};

class stop_token {
public:
    inline stop_token() noexcept = default;

    [[nodiscard]] MTHREAD_CORE_API bool requested() const noexcept;
    // Loop-friendly boolean wait helper: returns `true` when `d` elapses, `false` if stop was
    // requested. Retained intentionally as `bool` (use `check()` or `_in()` verbs for `result`).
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
            state_.get(), fn::unique_fn<void() noexcept>{std::forward<Fn>(fn)});
        if (id == 0) {
            return {};
        }
        return stop_hook{state_, id};
    }

    // Calls `fn(*owner)` once on stop (or immediately if already stopped) only while `owner` is
    // still alive. The temporary strong reference is dropped after `fn` returns, with no stop
    // mutex held; `~T()` may therefore run on the thread that requested stop (safe even if `~T()`
    // destroys a `stop_hook` registered on the same `stop_source`).
    template <typename T, typename Fn>
        requires std::is_nothrow_invocable_v<std::decay_t<Fn>&, T&> &&
                 std::constructible_from<std::decay_t<Fn>, Fn>
    [[nodiscard]] stop_hook on_request_weak(std::weak_ptr<T> owner, Fn&& fn) const {
        if (!state_ || owner.expired()) {
            return {};
        }
        return on_request([weak_owner = std::move(owner),
                           cb = std::decay_t<Fn>(std::forward<Fn>(fn))]() mutable noexcept {
            if (auto locked = weak_owner.lock()) {
                std::invoke(cb, *locked);
            }
        });
    }

    [[nodiscard]] inline bool valid() const noexcept { return static_cast<bool>(state_); }

    friend inline bool operator==(const stop_token&, const stop_token&) noexcept = default;

private:
    friend class stop_source;
    friend MTHREAD_CORE_API bool register_stop_waiter(const stop_token& tok,
                                                      stop_waiter& node) noexcept;
    friend MTHREAD_CORE_API void unregister_stop_waiter(const stop_token& tok,
                                                        stop_waiter& node) noexcept;

    explicit inline stop_token(core::stop_state_ptr state) noexcept : state_(std::move(state)) {}

    core::stop_state_ptr state_;
};

class stop_source {
public:
    MTHREAD_CORE_API stop_source();

    [[nodiscard]] inline stop_token token() const noexcept { return stop_token{state_}; }
    MTHREAD_CORE_API bool request_stop() noexcept;
    [[nodiscard]] MTHREAD_CORE_API bool stop_requested() const noexcept;
    // Forwards stop requests from `parent` to this source without holding a strong reference or
    // returning a `stop_hook`. Cycle-free (safe for self-link or mutual links); expired children
    // are pruned on subsequent `link()` calls.
    MTHREAD_CORE_API void link(const stop_token& parent) const;

private:
    core::stop_state_ptr state_;
};

} // namespace mthread
