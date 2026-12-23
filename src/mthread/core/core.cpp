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
