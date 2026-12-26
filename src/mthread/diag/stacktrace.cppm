module;
#include <mthread/macros.hpp>

export module mthread.diag:stacktrace;

import std;

export namespace mthread {

struct stack_frame {
    std::uintptr_t address{0};
    std::size_t offset{0};
    std::string symbol{};
    std::string module{};
};

class stacktrace {
public:
    inline stacktrace() noexcept = default;
    inline explicit stacktrace(std::vector<stack_frame> frames) noexcept
        : frames_(std::move(frames)) {}

    [[nodiscard]] static MTHREAD_DIAG_API bool is_supported() noexcept;
    [[nodiscard]] static MTHREAD_DIAG_API std::size_t
    capture_addresses(std::span<std::uintptr_t> out, std::size_t skip = 0) noexcept;
    [[nodiscard]] static MTHREAD_DIAG_API stacktrace capture(std::size_t skip = 0,
                                                             std::size_t max_depth = 64) noexcept;

    [[nodiscard]] inline bool empty() const noexcept { return frames_.empty(); }
    [[nodiscard]] inline std::size_t size() const noexcept { return frames_.size(); }
    [[nodiscard]] inline const std::vector<stack_frame>& frames() const noexcept { return frames_; }
    [[nodiscard]] inline auto begin() const noexcept { return frames_.begin(); }
    [[nodiscard]] inline auto end() const noexcept { return frames_.end(); }
    [[nodiscard]] inline const stack_frame& operator[](std::size_t idx) const noexcept {
        return frames_[idx];
    }

private:
    std::vector<stack_frame> frames_;
};

} // namespace mthread
