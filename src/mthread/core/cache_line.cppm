module;
#include <mthread/macros.hpp>

export module mthread.core:cache_line;

import std;

export namespace mthread {

#if defined(__APPLE__) && defined(__aarch64__)
inline constexpr std::size_t cache_line_size = 128;
#else
inline constexpr std::size_t cache_line_size = 64;
#endif

template <typename T> struct alignas(cache_line_size) cache_aligned {
    T value{};

    [[nodiscard]] constexpr T* operator->() noexcept { return std::addressof(value); }
    [[nodiscard]] constexpr const T* operator->() const noexcept { return std::addressof(value); }

    [[nodiscard]] constexpr T& operator*() & noexcept { return value; }
    [[nodiscard]] constexpr const T& operator*() const& noexcept { return value; }
    [[nodiscard]] constexpr T&& operator*() && noexcept { return std::move(value); }
    [[nodiscard]] constexpr const T&& operator*() const&& noexcept { return std::move(value); }

    [[nodiscard]] constexpr T& get() & noexcept { return value; }
    [[nodiscard]] constexpr const T& get() const& noexcept { return value; }
};

MTHREAD_CORE_API void cpu_pause() noexcept;

inline void cpu_yield() noexcept {
    std::this_thread::yield();
}

} // namespace mthread
