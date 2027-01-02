module;
#include <cstdio>
#include <mthread/macros.hpp>

module mthread.core;

import std;

extern "C" {

[[noreturn]] MTHREAD_CORE_API void
mthread_on_assert_fail(const char* file, int line, const char* func, const char* expr) noexcept {
    // Use stdio rather than std::cerr to avoid iostream locking/allocation/destruction-order traps.
    (void)std::fprintf(stderr, "Mthread assertion failed: (%s) at %s:%d in %s\n",
                       expr != nullptr ? expr : "<unknown>", file != nullptr ? file : "<unknown>",
                       line, func != nullptr ? func : "<unknown>");
    (void)std::fflush(stderr);
    std::abort();
}

} // extern "C"

namespace mthread {

#if !MTHREAD_NO_EXCEPTIONS
error_exception::error_exception(error err) noexcept : err_(err) {}

error_exception::~error_exception() noexcept = default;

const char* error_exception::what() const noexcept {
    return err_.message().data();
}

error error_from_current_exception() noexcept {
    const auto eptr = std::current_exception();
    if (!eptr) {
        return {};
    }
    try {
        std::rethrow_exception(eptr);
    } catch (const error_exception& ex) {
        return ex.value();
    } catch (const std::bad_alloc&) {
        return error{errc::resource_exhausted};
    } catch (const std::system_error& ex) {
        if (ex.code() == std::errc::resource_unavailable_try_again ||
            ex.code() == std::errc::not_enough_memory) {
            return error{errc::resource_exhausted};
        }
        return error{errc::misuse};
    } catch (...) {
        return error{errc::misuse};
    }
}
#endif

} // namespace mthread
