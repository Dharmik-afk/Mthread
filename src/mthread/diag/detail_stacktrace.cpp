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

module mthread.diag;

import std;

namespace mthread {

#if !(defined(MTHREAD_HAS_STD_STACKTRACE) && MTHREAD_HAS_STD_STACKTRACE) &&                        \
    defined(MTHREAD_HAS_UNWIND_BACKTRACE) && MTHREAD_HAS_UNWIND_BACKTRACE
namespace {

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

} // namespace
#endif

bool stacktrace::is_supported() noexcept {
#if (defined(MTHREAD_HAS_STD_STACKTRACE) && MTHREAD_HAS_STD_STACKTRACE) ||                         \
    (defined(MTHREAD_HAS_UNWIND_BACKTRACE) && MTHREAD_HAS_UNWIND_BACKTRACE) ||                     \
    (defined(MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE) && MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE)
    return true;
#else
    return false;
#endif
}

stacktrace stacktrace::capture(std::size_t skip, std::size_t max_depth) noexcept {
    if (max_depth == 0) {
        return {};
    }
#if !MTHREAD_NO_EXCEPTIONS
    try {
#endif
        constexpr std::size_t hard_cap = 256;
        const std::size_t depth = std::min(max_depth, hard_cap);
        std::vector<stack_frame> frames;

#if defined(MTHREAD_HAS_STD_STACKTRACE) && MTHREAD_HAS_STD_STACKTRACE
        const auto native = std::stacktrace::current(skip + 1, depth);
        frames.reserve(native.size());
        for (const auto& entry : native) {
            frames.push_back(stack_frame{
                .address = reinterpret_cast<std::uintptr_t>(entry.native_handle()), // NOLINT
                .offset = 0,
                .symbol = entry.description(),
            });
        }
#elif defined(MTHREAD_HAS_UNWIND_BACKTRACE) && MTHREAD_HAS_UNWIND_BACKTRACE
        std::array<std::uintptr_t, hard_cap> pcs{};
        unwind_cursor cursor{
            .out = pcs.data(),
            .count = 0,
            .capacity = depth,
            .to_skip = skip + 1,
        };
        (void)_Unwind_Backtrace(&unwind_callback, &cursor);
        frames.reserve(cursor.count);
        for (std::size_t i = 0; i < cursor.count; ++i) {
            const std::uintptr_t pc = pcs[i];
            stack_frame frame{.address = pc, .offset = 0, .symbol = {}};
#if defined(MTHREAD_HAS_DLADDR) && MTHREAD_HAS_DLADDR
            Dl_info info{};
            // NOLINTNEXTLINE(performance-no-int-to-ptr) -- POSIX dladdr expects const void* PC
            if (dladdr(reinterpret_cast<const void*>(pc), &info) != 0 &&
                info.dli_sname != nullptr) {
                frame.symbol = info.dli_sname;
                const auto base = reinterpret_cast<std::uintptr_t>(info.dli_saddr);
                if (pc >= base) {
                    frame.offset = static_cast<std::size_t>(pc - base);
                }
            }
#endif
            frames.push_back(std::move(frame));
        }
#elif defined(MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE) && MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE
        std::array<void*, hard_cap> pcs{};
        const DWORD captured = CaptureStackBackTrace(
            static_cast<DWORD>(skip + 1), static_cast<DWORD>(depth), pcs.data(), nullptr);
        frames.reserve(captured);
        for (DWORD i = 0; i < captured; ++i) {
            frames.push_back(stack_frame{
                .address = reinterpret_cast<std::uintptr_t>(pcs[i]),
                .offset = 0,
                .symbol = {},
            });
        }
#else
        (void)skip;
        (void)depth;
#endif
        return stacktrace{std::move(frames)};
#if !MTHREAD_NO_EXCEPTIONS
    } catch (...) {
        return {};
    }
#endif
}

} // namespace mthread
