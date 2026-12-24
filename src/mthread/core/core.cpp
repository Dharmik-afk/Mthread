module;
#include <mthread/macros.hpp>

module mthread.core;

import std;

namespace mthread::core::detail {

void on_assert_fail(const char* file, int line, const char* func, const char* expr) noexcept {
    std::cerr << "Mthread assertion failed: (" << (expr ? expr : "<unknown>") << ") at "
              << (file ? file : "<unknown>") << ':' << line << " in " << (func ? func : "<unknown>")
              << '\n';
    std::cerr.flush();
    std::abort();
}

} // namespace mthread::core::detail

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
