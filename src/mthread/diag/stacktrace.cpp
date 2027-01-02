module;
#include <mthread/macros.hpp>

#if defined(MTHREAD_HAS_STD_STACKTRACE) && MTHREAD_HAS_STD_STACKTRACE
#include <stacktrace>
#elif defined(MTHREAD_HAS_UNWIND_BACKTRACE) && MTHREAD_HAS_UNWIND_BACKTRACE
#include <unwind.h>
#if defined(MTHREAD_HAS_DLADDR) && MTHREAD_HAS_DLADDR
#include <dlfcn.h>
#endif
#elif defined(MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE) && MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#if defined(MTHREAD_HAS_CXXABI) && MTHREAD_HAS_CXXABI
#include <cxxabi.h>
#endif

#if defined(_MSC_VER)
#define MTHREAD_STACKTRACE_NOINLINE __declspec(noinline)
#else
#define MTHREAD_STACKTRACE_NOINLINE [[gnu::noinline]]
#endif

module mthread.diag;

import std;

namespace mthread {

namespace {

#if !(defined(MTHREAD_HAS_STD_STACKTRACE) && MTHREAD_HAS_STD_STACKTRACE) &&                        \
    defined(MTHREAD_HAS_UNWIND_BACKTRACE) && MTHREAD_HAS_UNWIND_BACKTRACE
struct unwind_cursor {
    std::uintptr_t* out{nullptr};
    std::size_t count{0};
    std::size_t capacity{0};
    std::size_t to_skip{0};
};

_Unwind_Reason_Code unwind_callback(_Unwind_Context* ctx, void* arg) noexcept {
    auto* state = static_cast<unwind_cursor*>(arg);
    const auto pc = static_cast<std::uintptr_t>(_Unwind_GetIP(ctx));
    if (pc == 0) {
        return _URC_END_OF_STACK;
    }
    if (state->to_skip > 0) {
        --state->to_skip;
        return _URC_NO_REASON;
    }
    if (state->count >= state->capacity) {
        return _URC_END_OF_STACK;
    }
    state->out[state->count++] = pc;
    return state->count >= state->capacity ? _URC_END_OF_STACK : _URC_NO_REASON;
}
#endif

MTHREAD_STACKTRACE_NOINLINE std::size_t
capture_addresses_impl(std::uintptr_t* out, std::size_t capacity, std::size_t skip) noexcept {
    if (out == nullptr || capacity == 0 || skip == std::numeric_limits<std::size_t>::max()) {
        return 0;
    }
    const std::size_t total_skip = skip + 1;
#if defined(MTHREAD_HAS_STD_STACKTRACE) && MTHREAD_HAS_STD_STACKTRACE
#if !MTHREAD_NO_EXCEPTIONS
    try {
#endif
        const auto native = std::stacktrace::current(total_skip, capacity);
        std::size_t count = 0;
        for (const auto& entry : native) {
            if (count >= capacity) {
                break;
            }
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
            out[count++] = reinterpret_cast<std::uintptr_t>(entry.native_handle());
        }
        return count;
#if !MTHREAD_NO_EXCEPTIONS
    } catch (...) {
        return 0;
    }
#endif
#elif defined(MTHREAD_HAS_UNWIND_BACKTRACE) && MTHREAD_HAS_UNWIND_BACKTRACE
    unwind_cursor cursor{
        .out = out,
        .count = 0,
        .capacity = capacity,
        .to_skip = total_skip,
    };
    (void)_Unwind_Backtrace(&unwind_callback, &cursor);
    return cursor.count;
#elif defined(MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE) && MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE
    if (total_skip > static_cast<std::size_t>(std::numeric_limits<DWORD>::max())) {
        return 0;
    }
    constexpr std::size_t hard_cap = 256;
    const std::size_t capped = std::min(capacity, hard_cap);
    std::array<void*, hard_cap> pcs{};
    const DWORD captured = CaptureStackBackTrace(static_cast<DWORD>(total_skip),
                                                 static_cast<DWORD>(capped), pcs.data(), nullptr);
    for (DWORD i = 0; i < captured; ++i) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        out[i] = reinterpret_cast<std::uintptr_t>(pcs[i]);
    }
    return static_cast<std::size_t>(captured);
#else
    (void)total_skip;
    return 0;
#endif
}

#if !(defined(MTHREAD_HAS_STD_STACKTRACE) && MTHREAD_HAS_STD_STACKTRACE) &&                        \
    defined(MTHREAD_HAS_DLADDR) && MTHREAD_HAS_DLADDR
std::string resolve_symbol_name(const char* mangled) {
    if (mangled == nullptr) {
        return {};
    }
#if defined(MTHREAD_HAS_CXXABI) && MTHREAD_HAS_CXXABI
    int status = -1;
    auto free_deleter = [](char* p) noexcept {
        std::free(p); // NOLINT(cppcoreguidelines-no-malloc) -- POSIX __cxa_demangle contract
    };
    std::unique_ptr<char, decltype(free_deleter)> demangled(
        ::abi::__cxa_demangle(mangled, nullptr, nullptr, &status), free_deleter);
    if (demangled) {
        return (status == 0) ? std::string{demangled.get()} : std::string{mangled};
    }
#endif
    return std::string{mangled};
}
#endif

} // namespace

bool stacktrace::is_supported() noexcept {
#if (defined(MTHREAD_HAS_STD_STACKTRACE) && MTHREAD_HAS_STD_STACKTRACE) ||                         \
    (defined(MTHREAD_HAS_UNWIND_BACKTRACE) && MTHREAD_HAS_UNWIND_BACKTRACE) ||                     \
    (defined(MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE) && MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE)
    return true;
#else
    return false;
#endif
}

MTHREAD_STACKTRACE_NOINLINE std::size_t stacktrace::capture_addresses(std::span<std::uintptr_t> out,
                                                                      std::size_t skip) noexcept {
    if (skip == std::numeric_limits<std::size_t>::max()) {
        return 0;
    }
    return capture_addresses_impl(out.data(), out.size(), skip + 1);
}

MTHREAD_STACKTRACE_NOINLINE stacktrace stacktrace::capture(std::size_t skip,
                                                           std::size_t max_depth) noexcept {
    if (max_depth == 0 || skip == std::numeric_limits<std::size_t>::max()) {
        return {};
    }
#if !MTHREAD_NO_EXCEPTIONS
    try {
#endif
        constexpr std::size_t hard_cap = 256;
        const std::size_t depth = std::min(max_depth, hard_cap);
        const std::size_t total_skip = skip + 1;
        std::vector<stack_frame> frames;

#if defined(MTHREAD_HAS_STD_STACKTRACE) && MTHREAD_HAS_STD_STACKTRACE
        const auto native = std::stacktrace::current(total_skip, depth);
        frames.reserve(native.size());
        for (const auto& entry : native) {
            frames.push_back(stack_frame{
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
                .address = reinterpret_cast<std::uintptr_t>(entry.native_handle()),
                .offset = 0,
                .symbol = entry.description(),
                .module = {},
            });
        }
#else
    std::array<std::uintptr_t, hard_cap> pcs{};
    const std::size_t count = capture_addresses_impl(pcs.data(), depth, total_skip);
    frames.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const std::uintptr_t pc = pcs[i];
        stack_frame frame{.address = pc, .offset = 0, .symbol = {}, .module = {}};
#if defined(MTHREAD_HAS_DLADDR) && MTHREAD_HAS_DLADDR
        Dl_info info{};
        // NOLINTNEXTLINE(performance-no-int-to-ptr) -- POSIX dladdr expects const void* PC
        if (dladdr(reinterpret_cast<const void*>(pc), &info) != 0) {
            if (info.dli_fname != nullptr) {
                frame.module = info.dli_fname;
            }
            if (info.dli_sname != nullptr) {
                frame.symbol = resolve_symbol_name(info.dli_sname);
                if (info.dli_saddr != nullptr) {
                    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
                    const auto base = reinterpret_cast<std::uintptr_t>(info.dli_saddr);
                    if (pc >= base) {
                        frame.offset = static_cast<std::size_t>(pc - base);
                    }
                }
            }
        }
#endif
        frames.push_back(std::move(frame));
    }
#endif
        return stacktrace{std::move(frames)};
#if !MTHREAD_NO_EXCEPTIONS
    } catch (...) {
        return {};
    }
#endif
}

} // namespace mthread
