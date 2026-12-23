module;
#include <mthread/macros.hpp>

export module mthread.core:stop_token;

import std;
import :cache_line;
import :intrusive;

export namespace mthread::core::detail {

struct inplace_stop_callback_base {
    inplace_stop_callback_base* prev = nullptr;
    inplace_stop_callback_base* next = nullptr;
    void (*execute)(inplace_stop_callback_base*) noexcept = nullptr;
    bool* removed_during_callback = nullptr;
};

} // namespace mthread::core::detail

export namespace mthread {

class inplace_stop_source;
class inplace_stop_token;

template <typename Callback> class inplace_stop_callback;

class never_stop_token {
public:
    template <typename> struct callback_type {
        explicit constexpr callback_type(never_stop_token, auto&&) noexcept {}
    };

    [[nodiscard]] static constexpr inline bool stop_requested() noexcept { return false; }
    [[nodiscard]] static constexpr inline bool stop_possible() noexcept { return false; }
    friend constexpr bool operator==(never_stop_token, never_stop_token) noexcept = default;
};

// Non-owning handle to an inplace_stop_source.
// Lifetime contract: the originating inplace_stop_source must outlive all tokens and callbacks.
class inplace_stop_token {
public:
    template <typename Callback> using callback_type = inplace_stop_callback<Callback>;

    constexpr inline inplace_stop_token() noexcept = default;

    [[nodiscard]] inline bool stop_requested() const noexcept;
    [[nodiscard]] constexpr inline bool stop_possible() const noexcept {
        return source_ != nullptr;
    }
    inline void swap(inplace_stop_token& other) noexcept { std::swap(source_, other.source_); }

    friend constexpr bool operator==(const inplace_stop_token&,
                                     const inplace_stop_token&) noexcept = default;

private:
    friend class inplace_stop_source;
    template <typename> friend class inplace_stop_callback;

    explicit constexpr inline inplace_stop_token(const inplace_stop_source* source) noexcept
        : source_(source) {}

    const inplace_stop_source* source_ = nullptr;
};

class MTHREAD_CORE_API inplace_stop_source {
public:
    inplace_stop_source() noexcept = default;
    ~inplace_stop_source() noexcept;

    inplace_stop_source(const inplace_stop_source&) = delete;
    inplace_stop_source& operator=(const inplace_stop_source&) = delete;
    inplace_stop_source(inplace_stop_source&&) = delete;
    inplace_stop_source& operator=(inplace_stop_source&&) = delete;

    [[nodiscard]] static constexpr inline bool stop_possible() noexcept { return true; }
    [[nodiscard]] inline bool stop_requested() const noexcept {
        return (state_.load(std::memory_order_acquire) & stop_requested_flag) != 0;
    }
    [[nodiscard]] inline inplace_stop_token get_token() const noexcept {
        return inplace_stop_token{this};
    }

    bool request_stop() noexcept;

private:
    template <typename> friend class inplace_stop_callback;

    static constexpr std::uint8_t stop_requested_flag = 1;
    static constexpr std::uint8_t locked_flag = 2;

    void lock() const noexcept;
    void unlock() const noexcept;
    bool try_lock_unless_stop_requested(bool set_stop) const noexcept;
    bool try_add_callback(core::detail::inplace_stop_callback_base* cb) const noexcept;
    void remove_callback(core::detail::inplace_stop_callback_base* cb) const noexcept;

    mutable std::atomic<std::uint8_t> state_{0};
    mutable core::detail::inplace_stop_callback_base* callbacks_ = nullptr;
    mutable core::detail::inplace_stop_callback_base* executing_cb_ = nullptr;
    mutable std::thread::id notify_thread_{};
};

inline bool inplace_stop_token::stop_requested() const noexcept {
    return source_ != nullptr && source_->stop_requested();
}

template <typename Callback>
class inplace_stop_callback final : private core::detail::inplace_stop_callback_base {
public:
    template <typename Init>
        requires std::constructible_from<Callback, Init> && std::invocable<Callback&>
    explicit inplace_stop_callback(inplace_stop_token token, Init&& init) noexcept
        : callback_(std::forward<Init>(init)), source_(token.source_) {
        this->execute = &execute_impl;
        if (source_ != nullptr && !source_->try_add_callback(this)) {
            source_ = nullptr;
            callback_();
        }
    }

    ~inplace_stop_callback() noexcept {
        if (source_ != nullptr) {
            source_->remove_callback(this);
        }
    }

    inplace_stop_callback(const inplace_stop_callback&) = delete;
    inplace_stop_callback& operator=(const inplace_stop_callback&) = delete;
    inplace_stop_callback(inplace_stop_callback&&) = delete;
    inplace_stop_callback& operator=(inplace_stop_callback&&) = delete;

private:
    static void execute_impl(core::detail::inplace_stop_callback_base* base) noexcept {
        auto* self = static_cast<inplace_stop_callback*>(base);
        self->callback_();
    }

    Callback callback_;
    const inplace_stop_source* source_ = nullptr;
};

template <typename Callback>
inplace_stop_callback(inplace_stop_token, Callback) -> inplace_stop_callback<Callback>;

template <typename Token, typename Callback> struct stop_callback_for {
    using type = typename std::remove_cvref_t<Token>::template callback_type<Callback>;
};

template <typename Callback> struct stop_callback_for<std::stop_token, Callback> {
    using type = std::stop_callback<Callback>;
};

template <typename Token, typename Callback>
using stop_callback_for_t = typename stop_callback_for<std::remove_cvref_t<Token>, Callback>::type;

template <typename ParentToken = inplace_stop_token> class linked_stop_source {
    struct on_parent_stop {
        inplace_stop_source* target;
        void operator()() const noexcept { target->request_stop(); }
    };

public:
    explicit linked_stop_source(ParentToken parent) noexcept
        : parent_cb_(std::move(parent), on_parent_stop{&source_}) {}

    linked_stop_source(const linked_stop_source&) = delete;
    linked_stop_source& operator=(const linked_stop_source&) = delete;
    linked_stop_source(linked_stop_source&&) = delete;
    linked_stop_source& operator=(linked_stop_source&&) = delete;

    [[nodiscard]] inline inplace_stop_token get_token() const noexcept {
        return source_.get_token();
    }
    inline bool request_stop() noexcept { return source_.request_stop(); }
    [[nodiscard]] inline bool stop_requested() const noexcept { return source_.stop_requested(); }
    [[nodiscard]] inline inplace_stop_source& source() noexcept { return source_; }

private:
    inplace_stop_source source_{};
    stop_callback_for_t<ParentToken, on_parent_stop> parent_cb_;
};

template <typename ParentToken> linked_stop_source(ParentToken) -> linked_stop_source<ParentToken>;

class std_stop_bridge {
    struct forward_stop {
        std::stop_source target;
        inline void operator()() noexcept { target.request_stop(); }
    };

public:
    inline std_stop_bridge(inplace_stop_token mthread_token, std::stop_source std_source) noexcept
        : cb_(mthread_token, forward_stop{std::move(std_source)}) {}

    std_stop_bridge(const std_stop_bridge&) = delete;
    std_stop_bridge& operator=(const std_stop_bridge&) = delete;
    std_stop_bridge(std_stop_bridge&&) = delete;
    std_stop_bridge& operator=(std_stop_bridge&&) = delete;

private:
    inplace_stop_callback<forward_stop> cb_;
};

} // namespace mthread
