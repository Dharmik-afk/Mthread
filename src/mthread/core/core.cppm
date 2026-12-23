module;
#include <mthread/macros.hpp>

export module mthread.core;

import std;

export namespace mthread {

struct version_info {
    int major;
    int minor;
    int patch;
    std::string_view string;
};

[[nodiscard]] constexpr version_info library_version() noexcept {
    return {
        .major = MTHREAD_VERSION_MAJOR,
        .minor = MTHREAD_VERSION_MINOR,
        .patch = MTHREAD_VERSION_PATCH,
        .string = MTHREAD_VERSION_STRING,
    };
}

} // namespace mthread

export namespace mthread::core::detail {

[[noreturn]] MTHREAD_CORE_API void on_assert_fail(const char* file, int line, const char* func,
                                                  const char* expr) noexcept;

} // namespace mthread::core::detail
