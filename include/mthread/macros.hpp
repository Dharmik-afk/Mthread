#pragma once

// Macro-only header: NEVER include standard library or OS headers here,
// as this file may be #included in Global Module Fragments or import std; TUs.
#include <mthread/version.hpp>

#if defined(_WIN32) || defined(__CYGWIN__)
#define MTHREAD_SYMBOL_EXPORT __declspec(dllexport)
#define MTHREAD_SYMBOL_IMPORT __declspec(dllimport)
#elif defined(__GNUC__) || defined(__clang__)
#define MTHREAD_SYMBOL_EXPORT __attribute__((visibility("default")))
#define MTHREAD_SYMBOL_IMPORT __attribute__((visibility("default")))
#else
#define MTHREAD_SYMBOL_EXPORT
#define MTHREAD_SYMBOL_IMPORT
#endif

#if defined(MTHREAD_SHARED)
#if defined(MTHREAD_EXPORTS)
#define MTHREAD_API MTHREAD_SYMBOL_EXPORT
#else
#define MTHREAD_API MTHREAD_SYMBOL_IMPORT
#endif
#else
#define MTHREAD_API
#endif

#if defined(MTHREAD_TIME_SHARED)
#if defined(MTHREAD_TIME_EXPORTS)
#define MTHREAD_TIME_API MTHREAD_SYMBOL_EXPORT
#else
#define MTHREAD_TIME_API MTHREAD_SYMBOL_IMPORT
#endif
#else
#define MTHREAD_TIME_API
#endif

#if defined(MTHREAD_FN_SHARED)
#if defined(MTHREAD_FN_EXPORTS)
#define MTHREAD_FN_API MTHREAD_SYMBOL_EXPORT
#else
#define MTHREAD_FN_API MTHREAD_SYMBOL_IMPORT
#endif
#else
#define MTHREAD_FN_API
#endif

#if defined(MTHREAD_CORE_SHARED)
#if defined(MTHREAD_CORE_EXPORTS)
#define MTHREAD_CORE_API MTHREAD_SYMBOL_EXPORT
#else
#define MTHREAD_CORE_API MTHREAD_SYMBOL_IMPORT
#endif
#else
#define MTHREAD_CORE_API
#endif

#if defined(MTHREAD_WAIT_SHARED)
#if defined(MTHREAD_WAIT_EXPORTS)
#define MTHREAD_WAIT_API MTHREAD_SYMBOL_EXPORT
#else
#define MTHREAD_WAIT_API MTHREAD_SYMBOL_IMPORT
#endif
#else
#define MTHREAD_WAIT_API
#endif

#if defined(MTHREAD_OS_SHARED)
#if defined(MTHREAD_OS_EXPORTS)
#define MTHREAD_OS_API MTHREAD_SYMBOL_EXPORT
#else
#define MTHREAD_OS_API MTHREAD_SYMBOL_IMPORT
#endif
#else
#define MTHREAD_OS_API
#endif

#if defined(MTHREAD_DIAG_SHARED)
#if defined(MTHREAD_DIAG_EXPORTS)
#define MTHREAD_DIAG_API MTHREAD_SYMBOL_EXPORT
#else
#define MTHREAD_DIAG_API MTHREAD_SYMBOL_IMPORT
#endif
#else
#define MTHREAD_DIAG_API
#endif

#if defined(MTHREAD_SYNC_SHARED)
#if defined(MTHREAD_SYNC_EXPORTS)
#define MTHREAD_SYNC_API MTHREAD_SYMBOL_EXPORT
#else
#define MTHREAD_SYNC_API MTHREAD_SYMBOL_IMPORT
#endif
#else
#define MTHREAD_SYNC_API
#endif

#if defined(MTHREAD_EXEC_SHARED)
#if defined(MTHREAD_EXEC_EXPORTS)
#define MTHREAD_EXEC_API MTHREAD_SYMBOL_EXPORT
#else
#define MTHREAD_EXEC_API MTHREAD_SYMBOL_IMPORT
#endif
#else
#define MTHREAD_EXEC_API
#endif

#if defined(MTHREAD_MEMORY_SHARED)
#if defined(MTHREAD_MEMORY_EXPORTS)
#define MTHREAD_MEMORY_API MTHREAD_SYMBOL_EXPORT
#else
#define MTHREAD_MEMORY_API MTHREAD_SYMBOL_IMPORT
#endif
#else
#define MTHREAD_MEMORY_API
#endif

#if defined(MTHREAD_SIM_SHARED)
#if defined(MTHREAD_SIM_EXPORTS)
#define MTHREAD_SIM_API MTHREAD_SYMBOL_EXPORT
#else
#define MTHREAD_SIM_API MTHREAD_SYMBOL_IMPORT
#endif
#else
#define MTHREAD_SIM_API
#endif

#if defined(MTHREAD_CORO_SHARED)
#if defined(MTHREAD_CORO_EXPORTS)
#define MTHREAD_CORO_API MTHREAD_SYMBOL_EXPORT
#else
#define MTHREAD_CORO_API MTHREAD_SYMBOL_IMPORT
#endif
#else
#define MTHREAD_CORO_API
#endif

#if defined(MTHREAD_MANAGER_SHARED)
#if defined(MTHREAD_MANAGER_EXPORTS)
#define MTHREAD_MANAGER_API MTHREAD_SYMBOL_EXPORT
#else
#define MTHREAD_MANAGER_API MTHREAD_SYMBOL_IMPORT
#endif
#else
#define MTHREAD_MANAGER_API
#endif

#if defined(_MSC_VER)
// MSVC retains dllexport from mthread.core's GMF inside module BMIs when fail() invokes
// MTHREAD_REQUIRE, causing C4273 when downstream DLLs include this header as dllimport.
#pragma warning(push)
#pragma warning(disable : 4273)
#endif
extern "C" {
[[noreturn]] MTHREAD_CORE_API void
mthread_on_assert_fail(const char* file, int line, const char* func, const char* expr) noexcept;
}
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#if defined(NDEBUG)
#define MTHREAD_ASSERT(expr) ((void)0)
#else
#define MTHREAD_ASSERT(expr)                                                                       \
    (static_cast<bool>(expr) ? void(0)                                                             \
                             : ::mthread_on_assert_fail(__FILE__, __LINE__, __func__, #expr))
#endif

#define MTHREAD_REQUIRE(expr)                                                                      \
    (static_cast<bool>(expr) ? void(0)                                                             \
                             : ::mthread_on_assert_fail(__FILE__, __LINE__, __func__, #expr))

#define MTHREAD_CO_TRY(var, expr)                                                                  \
    auto _mthread_try_res_##var = (expr);                                                          \
    if (!_mthread_try_res_##var) {                                                                 \
        co_return ::std::unexpected(_mthread_try_res_##var.error());                               \
    }                                                                                              \
    auto var = ::std::move(*_mthread_try_res_##var) // NOLINT(bugprone-macro-parentheses)

#define MTHREAD_CO_TRY_VOID(expr)                                                                  \
    do {                                                                                           \
        auto _mthread_try_void_res = (expr);                                                       \
        if (!_mthread_try_void_res) {                                                              \
            co_return ::std::unexpected(_mthread_try_void_res.error());                            \
        }                                                                                          \
    } while (false)
