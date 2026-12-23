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
};

MTHREAD_CORE_API void cpu_pause() noexcept;

inline void cpu_yield() noexcept {
    std::this_thread::yield();
}

} // namespace mthread

export namespace mthread::core::detail {

[[noreturn]] MTHREAD_CORE_API void on_assert_fail(const char* file, int line, const char* func,
                                                  const char* expr) noexcept;

} // namespace mthread::core::detail
