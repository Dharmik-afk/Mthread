# Mthread

A C++23 modules-first (`import std;`) multithreading, cooperative cancellation, synchronization, and worker pool library built with CMake 4.5+ and Ninja.

## Status

Currently at **v0.1.0** with the reworked public API implemented across **`mthread.core`**, **`mthread.sync`**, **`mthread.exec`**, **`mthread.diag`**, umbrella **`mthread`**, and **`examples/`**.

### Implemented Modules

- **`mthread.core`** (`mthread::core`):
  - **Time (`:time`)**: `clock` (`std::chrono::steady_clock`), `duration` (`std::chrono::nanoseconds`), and `time_point`.
  - **Errors & Results (`:result`)**: 1-byte lock-free `mthread::error`, `errc` (`ok`, `timed_out`, `cancelled`, `closed`, `invalid_argument`, `misuse`), `result<T>` (`std::expected<T, error>`), `ok` / `fail`, `MTHREAD_CO_TRY` / `MTHREAD_CO_TRY_VOID`, and optional exception bridge (`error_exception`, `value_or_throw`, `error_from_current_exception` when `MTHREAD_NO_EXCEPTIONS=0`).
  - **Cooperative Cancellation (`:stop`)**: Copyable reference-counted `stop_source` and `stop_token` (`.requested()`, `.sleep()`, `.check()`, `.on_request()`), movable RAII `stop_hook`, and `wait_options` (`timeout`, `stop`).
  - **Hardware Layout & Internals (`:cache_line`, `:unique_fn`)**: `cache_line_size` (64B / 128B Apple Silicon), `cache_aligned<T>`, `cpu_pause()`, `cpu_yield()`, and RTTI-safe move-only 48B SBO callable wrapper `mthread::core::detail::unique_fn`.
- **`mthread.sync`** (`mthread::sync`):
  - **Lock (`:lock`)**: Non-reentrant `lock` + RAII `lock_guard` (`make_lock()`, `.hold(opts)`, same-thread `errc::misuse` detection).
  - **Limit (`:limit`)**: Counting semaphore `limit` + RAII `limit_guard` (`make_limit(n)`, `.hold(opts)`).
  - **Bounded Queue (`:queue`)**: Thread-safe bounded MPMC `queue<T>` (`make_queue<T>(size)`, `.put()`, `.get()`, `.close()`), supporting move-only and non-default-constructible types.
  - **Event (`:event`)**: Manual-reset `event` (`make_event()`, `.set()`, `.reset()`, `.wait(opts)` returning `false` on timeout or `errc::cancelled` on stop).
- **`mthread.exec`** (`mthread::exec`):
  - **Tasks (`:task`)**: `task_state`, `is_final()`, `task<T>`, and `mthread::run(fn, args...)` with optional `stop_token` injection, `result<T>` unwrapping, RAII stop-and-join on drop, and move-only / non-default-constructible support.
  - **Worker Pool (`:worker_pool`)**: `pool_state`, `priority` (`low`, `normal`, `high` with aging after 100ms / 250ms), `worker_pool`, and `mthread::workers(count)` supporting `.run()`, `.run_after()`, `.run_at()`, `.run_every()`, graceful `.close()`, immediate `.stop()`, and worker-thread misuse detection.
- **`mthread.diag`** (`mthread::diag`, enabled when `MTHREAD_ENABLE_DIAG=ON`):
  - **Formatters (`:formatters`)**: `std::formatter` specializations for `version_info`, `errc`, `error`, `time_point`, `stop_token`, `task_state`, `pool_state`, and `priority`.
- **`mthread`** (`mthread::mthread`): Thin umbrella module re-exporting `mthread.core`, `mthread.sync`, `mthread.exec`, and enabled `mthread.diag`.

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

using namespace std::chrono_literals;

int main() {
    auto t = mthread::run(
        [](mthread::stop_token stop, int x) -> mthread::result<int> {
            if (!stop.sleep(10ms)) {
                return mthread::fail(mthread::errc::cancelled);
            }
            return mthread::ok(x * 2);
        },
        21);

    if (auto res = t.wait({.timeout = 500ms})) {
        std::println("Task result: {}", *res);
    } else {
        std::println(std::cerr, "Task failed: {}", res.error().message());
    }

    auto pool = mthread::workers(2).value();
    auto queued = pool.run(mthread::priority::high, [] { return 99; }).value();
    std::println("Pool result: {}", queued.wait().value());
    (void)pool.close();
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

# Run built examples
./build/dev/examples/mthread_example_tasks
./build/dev/examples/mthread_example_worker_pool
./build/dev/examples/mthread_example_sync
./build/dev/examples/mthread_example_queue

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
