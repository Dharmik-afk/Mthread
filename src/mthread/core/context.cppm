module;
#include <mthread/macros.hpp>

export module mthread.core:context;

import std;
import :stop_token;
import :clock;

export namespace mthread {

struct trace_id {
    std::uint64_t value{0};
    friend constexpr bool operator==(trace_id, trace_id) noexcept = default;
};

struct span_id {
    std::uint64_t value{0};
    friend constexpr bool operator==(span_id, span_id) noexcept = default;
};

struct task_context_settings {
    std::optional<inplace_stop_token> stop_token{};
    clock_source* clock{nullptr};
    std::optional<clock_source::time_point> deadline{};
    std::optional<mthread::trace_id> trace{};
    std::optional<mthread::span_id> span{};
    std::pmr::memory_resource* allocator{nullptr};
};

class [[nodiscard]] task_context {
public:
    constexpr inline task_context() noexcept = default;
    constexpr inline explicit task_context(const task_context_settings& settings) noexcept
        : task_context(background().with(settings)) {}

    [[nodiscard]] static constexpr inline task_context background() noexcept { return {}; }
    [[nodiscard]] MTHREAD_CORE_API static task_context current() noexcept;

    [[nodiscard]] constexpr inline inplace_stop_token stop_token() const noexcept {
        return shielded_ ? inplace_stop_token{} : stop_token_;
    }
    [[nodiscard]] constexpr inline bool is_shielded() const noexcept { return shielded_; }
    [[nodiscard]] inline clock_source& clock() const noexcept {
        return clock_ != nullptr ? *clock_ : steady_clock();
    }
    [[nodiscard]] constexpr inline std::optional<clock_source::time_point>
    deadline() const noexcept {
        return deadline_;
    }
    [[nodiscard]] constexpr inline mthread::trace_id trace() const noexcept { return trace_; }
    [[nodiscard]] constexpr inline mthread::span_id span() const noexcept { return span_; }
    [[nodiscard]] inline std::pmr::memory_resource* allocator() const noexcept {
        return allocator_ != nullptr ? allocator_ : std::pmr::get_default_resource();
    }

    // Derives a new context from *this.
    // - Switching to a different clock clears any inherited deadline unless `settings.deadline` is
    //   also explicitly provided.
    // - Setting a deadline on the same clock clamps to the tighter (earlier) deadline.
    [[nodiscard]] constexpr inline task_context
    with(const task_context_settings& settings) const noexcept {
        task_context next = *this;
        if (settings.stop_token) {
            next.stop_token_ = *settings.stop_token;
        }
        const bool clock_changed = settings.clock != nullptr && settings.clock != clock_;
        if (settings.clock != nullptr) {
            next.clock_ = settings.clock;
            if (clock_changed) {
                next.deadline_.reset();
            }
        }
        if (settings.deadline) {
            if (next.deadline_) {
                next.deadline_ = std::min(*next.deadline_, *settings.deadline);
            } else {
                next.deadline_ = *settings.deadline;
            }
        }
        if (settings.trace) {
            next.trace_ = *settings.trace;
        }
        if (settings.span) {
            next.span_ = *settings.span;
        }
        if (settings.allocator != nullptr) {
            next.allocator_ = settings.allocator;
        }
        return next;
    }

    template <typename Rep, typename Period>
    [[nodiscard]] inline task_context
    with_timeout(std::chrono::duration<Rep, Period> timeout) const noexcept {
        return with_deadline(clock().deadline_after(timeout));
    }

    [[nodiscard]] constexpr inline task_context
    with_deadline(clock_source::time_point dl) const noexcept {
        task_context next = *this;
        next.deadline_ = next.deadline_ ? std::min(*next.deadline_, dl) : dl;
        return next;
    }

    [[nodiscard]] constexpr inline task_context without_deadline() const noexcept {
        task_context next = *this;
        next.deadline_.reset();
        return next;
    }

    [[nodiscard]] constexpr inline task_context with_clock(clock_source& clk) const noexcept {
        task_context next = *this;
        if (next.clock_ != &clk) {
            next.clock_ = &clk;
            next.deadline_.reset();
        }
        return next;
    }

    [[nodiscard]] constexpr inline task_context shielded() const noexcept {
        task_context next = *this;
        next.shielded_ = true;
        return next;
    }

    [[nodiscard]] constexpr inline task_context unshielded() const noexcept {
        task_context next = *this;
        next.shielded_ = false;
        return next;
    }

private:
    friend class thread_context_guard;
    friend class thread_cancellation_shield;

    MTHREAD_CORE_API static task_context& tls_current() noexcept;

    inplace_stop_token stop_token_{};
    clock_source* clock_{nullptr};
    std::optional<clock_source::time_point> deadline_{};
    mthread::trace_id trace_{};
    mthread::span_id span_{};
    std::pmr::memory_resource* allocator_{nullptr};
    bool shielded_{false};
};

// Strictly thread-scoped RAII guard for synchronous regions.
// Never hold across a `co_await` that may resume on a different thread.
class MTHREAD_CORE_API thread_context_guard {
public:
    [[nodiscard]] explicit thread_context_guard(task_context next) noexcept;
    ~thread_context_guard() noexcept;

    thread_context_guard(const thread_context_guard&) = delete;
    thread_context_guard& operator=(const thread_context_guard&) = delete;
    thread_context_guard(thread_context_guard&&) = delete;
    thread_context_guard& operator=(thread_context_guard&&) = delete;

private:
    task_context previous_;
};

// Strictly thread-scoped cancellation shield for synchronous cleanup regions.
// Never hold across a `co_await` that may resume on a different thread.
class MTHREAD_CORE_API thread_cancellation_shield {
public:
    [[nodiscard]] explicit thread_cancellation_shield() noexcept;
    ~thread_cancellation_shield() noexcept;

    thread_cancellation_shield(const thread_cancellation_shield&) = delete;
    thread_cancellation_shield& operator=(const thread_cancellation_shield&) = delete;
    thread_cancellation_shield(thread_cancellation_shield&&) = delete;
    thread_cancellation_shield& operator=(thread_cancellation_shield&&) = delete;

private:
    thread_context_guard guard_;
};

} // namespace mthread
