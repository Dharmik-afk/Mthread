module;
#include <mthread/macros.hpp>

export module mthread.core;

import std;

export import :cache_line;
export import :time;
export import :result;
export import :unique_fn;
export import :stop;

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
