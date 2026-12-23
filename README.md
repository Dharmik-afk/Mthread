# Mthread

A C++23 modules-first (`import std;`) multithreading, structured concurrency, synchronization, and async I/O library built with CMake 4.5+ and Ninja.

## Status

Currently at **v0.0.2** (Core Foundations: `mthread.core`, `mthread.diag:formatters`, and umbrella `mthread`).

### Implemented Modules (`v0.0.2`)

- **`mthread.core`** (`mthread::core`):
  - **Errors & Results (`:result`)**: 8-byte lock-free `mthread::error`, `error_domain`, `errc`, `result<T>` (`std::expected<T, error>`), `ok` / `fail`, non-aliasing `format_message` / `message`, `MTHREAD_CO_TRY` / `MTHREAD_CO_TRY_VOID`, and optional exception bridge (`error_exception`, `value_or_throw`, `error_from_current_exception` when `MTHREAD_NO_EXCEPTIONS=0`).
  - **Zero-Alloc Cancellation (`:stop_token`)**: `never_stop_token`, `inplace_stop_source`, `inplace_stop_token`, `inplace_stop_callback`, `stop_callback_for_t`, `linked_stop_source`, and `std_stop_bridge` (`std::jthread` boundary).
  - **Clocks (`:clock`)**: RTTI-safe ops-table `clock_source`, `clock_source_base<Derived, IsVirtual>`, and `steady_clock()`.
  - **Task Context (`:context`)**: Immutable `task_context`, `task_context_settings`, strong-typed `trace_id` / `span_id`, and DSO-safe TLS guards (`thread_context_guard`, `thread_cancellation_shield`).
  - **Hardware Layout & Internals (`:cache_line`, `:intrusive`)**: `cache_line_size` (64B / 128B Apple Silicon), `cache_aligned<T>`, `cpu_pause()`, `cpu_yield()`, and `mthread::core::detail` (`spin_backoff`, `intrusive_slist`, `intrusive_dlist`).
  - **Concepts & CPOs (`:concepts`)**: `stop_token_like`, `operation_state`, `receiver`, `receiver_of`, `sender`, `sender_to`, `scheduler`, `awaiter`, `awaitable`, `async_stream`, and member-first P2300 CPOs.
- **`mthread.diag`** (`mthread::diag`, enabled when `MTHREAD_ENABLE_DIAG=ON`):
  - **Formatters (`:formatters`)**: `std::formatter` specializations for `version_info`, `error_domain`, `errc`, `error`, `clock_source::time_point`, `inplace_stop_token`, and `task_context`.
- **`mthread`** (`mthread::mthread`): Thin umbrella module re-exporting `mthread.core` and enabled sub-modules.

## Requirements

- CMake 4.5 or newer
- Ninja or Ninja Multi-Config generator
- C++23 compiler with `import std;` support:
  - Clang 19.1+ (`libc++` or `libstdc++`)
  - GCC 15+ (Linux) / GCC 16+ (macOS)
  - MSVC 14.36+ (Visual Studio 17.6+)

## Quick Example

```cpp
#include <mthread/macros.hpp>

import std;
import mthread;

mthread::result<int> validate_port(int port) {
    if (port <= 0 || port > 65535) {
        return mthread::fail(mthread::errc::invalid_argument);
    }
    return port;
}

int main() {
    mthread::inplace_stop_source stop;
    const mthread::task_context ctx{{
        .stop_token = stop.get_token(),
        .deadline = mthread::steady_clock().deadline_after(std::chrono::milliseconds{250}),
        .trace = mthread::trace_id{1},
    }};

    if (const auto res = validate_port(0); !res) {
        std::println(stderr, "Invalid configuration: {}", res.error());
    }
    return 0;
}
```

## Build, Test & Audit

```bash
# Dev (Debug + MTHREAD_WERROR=ON)
cmake --preset dev
cmake --build --preset dev
ctest --preset dev --output-on-failure

# Release, ASan+UBSan, and target-scoped -fno-exceptions -fno-rtti
cmake --preset release && cmake --build --preset release && ctest --preset release --output-on-failure
cmake --preset asan && cmake --build --preset asan && ctest --preset asan --output-on-failure
cmake --preset no-except && cmake --build --preset no-except && ctest --preset no-except --output-on-failure

# Shared libraries & diagnostics-disabled builds
cmake -B build/release-shared -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON -DMTHREAD_WERROR=ON
cmake --build build/release-shared && ctest --test-dir build/release-shared --output-on-failure

cmake -B build/no-diag -G Ninja -DMTHREAD_ENABLE_DIAG=OFF -DMTHREAD_WERROR=ON
cmake --build build/no-diag && ctest --test-dir build/no-diag --output-on-failure

# Cache-line & module hygiene audit
python3 scripts/check_cache_lines.py
```

## Documentation

- [Release Roadmap (`v0.0.1` – `v1.0.0`)](plan/roadmap.md)
- [Architecture Blueprint](plan/architecture.md)
- [Implementation & Verification Guide](plan/implementation-guide.md)
- [Contributing Guide](CONTRIBUTING.md)
- [Changelog](CHANGELOG.md)
- [Security Policy](SECURITY.md)

## License

Licensed under the Apache License v2.0 with LLVM Exceptions. See [LICENSE](LICENSE).
