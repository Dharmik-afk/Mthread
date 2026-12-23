module;
#include <mthread/macros.hpp>

export module mthread.core:clock;

import std;

export namespace mthread {

// Non-virtual dispatch table keeps `clock_source` ABI-compatible between
// `-fno-rtti` library builds and RTTI-enabled consumers/tests.
class clock_source {
public:
    using rep = std::chrono::nanoseconds::rep;
    using period = std::chrono::nanoseconds::period;
    using duration = std::chrono::nanoseconds;
    using time_point = std::chrono::time_point<clock_source, duration>;
    static constexpr bool is_steady = true;

    struct ops {
        time_point (*now)(const clock_source* self) noexcept;
        bool is_virtual{false};
    };

    clock_source(const clock_source&) = delete;
    clock_source& operator=(const clock_source&) = delete;
    clock_source(clock_source&&) = delete;
    clock_source& operator=(clock_source&&) = delete;

    [[nodiscard]] inline time_point now() const noexcept { return ops_->now(this); }
    [[nodiscard]] inline bool is_virtual() const noexcept { return ops_->is_virtual; }

    template <typename Rep, typename Period>
    [[nodiscard]] inline time_point
    deadline_after(std::chrono::duration<Rep, Period> timeout) const noexcept {
        return now() + std::chrono::duration_cast<duration>(timeout);
    }

protected:
    explicit constexpr inline clock_source(const ops* table) noexcept : ops_(table) {}
    ~clock_source() noexcept = default;

private:
    const ops* ops_;
};

template <typename Derived, bool IsVirtual = false> class clock_source_base : public clock_source {
    friend Derived;

private:
    static time_point dispatch_now(const clock_source* self) noexcept {
        return static_cast<const Derived*>(self)->now();
    }

    constexpr inline clock_source_base() noexcept : clock_source(&vtable) {}
    ~clock_source_base() noexcept = default;

public:
    static constexpr clock_source::ops vtable{
        .now = &dispatch_now,
        .is_virtual = IsVirtual,
    };
};

[[nodiscard]] MTHREAD_CORE_API clock_source& steady_clock() noexcept;

} // namespace mthread
