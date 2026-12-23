# Mthread Implementation & Verification Guide

## 1. CMake 4.5+ & Module Build Rules

- **Generator**: `Ninja` or `Ninja Multi-Config` only (`StdModuleConfig.cmake` rejects non-Ninja generators because Visual Studio generators do not build BMIs for `import std;`).
- **CMake 4.5 `import std;` Discovery**: CMake 4.5 does **not** use a `CXX_MODULE_STD` target property; `import std;` activates automatically via `CMAKE_CXX_STANDARD 23`, `CMAKE_CXX_SCAN_FOR_MODULES ON`, and `target_compile_features(... PUBLIC cxx_std_23)`. `StdModuleConfig.cmake` validates `CMAKE_CXX_COMPILER_IMPORT_STD` / `CMAKE_CXX_STDLIB_MODULES_JSON` and minimum compiler versions (`Clang >= 19.1`, `GCC >= 15` Linux / `>= 16` macOS, `MSVC >= 19.36`).
- **Shared Libraries (`BUILD_SHARED_LIBS=ON`)**: Sub-module targets omit hardcoded `STATIC`/`SHARED` and apply per-target visibility definitions (`MTHREAD_<MOD>_EXPORTS` private, `MTHREAD_<MOD>_SHARED` public via `$<TARGET_PROPERTY:TYPE>`) alongside `CXX_VISIBILITY_PRESET hidden` and `VISIBILITY_INLINES_HIDDEN ON`.
- **Generated Files `BASE_DIRS`**: Configured files (`generated/include/mthread/version.hpp`, `generated/src/mthread/mthread.cppm`) must explicitly list `${MTHREAD_GENERATED_INCLUDE_DIR}` and `${MTHREAD_GENERATED_SRC_DIR}` in `FILE_SET` `BASE_DIRS` for CMake 4.5 and `install(EXPORT ...)` compatibility.

## 2. Testing & `-fno-exceptions` Rules

- **Test Runner**: Uses [Mtest](https://github.com/Dharmik-afk/Mtest.git) via `find_package(mtest CONFIG QUIET)` with pinned `FetchContent` fallback (`GIT_TAG afd971dbb1d76555fce69b404b3416c6600fa098f3118f044eb482fe630afd84`, `FETCHCONTENT_UPDATES_DISCONNECTED ON`, and `FETCHCONTENT_SOURCE_DIR_MTEST` offline override).
- **Per-Target `-fno-exceptions`**: `MTHREAD_NO_EXCEPTIONS=ON` attaches `-fno-exceptions -fno-rtti` (MSVC `/EHs-c- /GR-`) **only** to `mthread_*` targets and `mthread_test_no_except_parity` (`PRIVATE`), never globally, so `mtest` remains unaffected.
- **External BMI Warnings**: `mthread_apply_warnings(... NO_WERROR)` keeps `-Werror` off on test targets that import external `mtest` modules while keeping `-Werror` strict on all `mthread_*` libraries and pure-Mthread parity targets.

## 3. Verified Local Toolchain Findings (`aarch64-unknown-linux-android24`)

Observed during `v0.0.1` verification (`Clang 21.1.8`, `libc++ 21`, `CMake 4.5.2`, `Ninja 1.13.2`):
- `MTHREAD_HAS_STD_MDSPAN = 1` (`std::mdspan` supported)
- `MTHREAD_HAS_STD_MOVE_ONLY_FUNCTION = 0` (`detail::unique_task<64>` required for portable SBO tasks)
- `MTHREAD_HAS_STD_STACKTRACE = 0` (stub/fallback required in `mthread.diag:stacktrace`)
- `sys/epoll.h` found; `liburing.h` and `numa.h` absent (`io_context` falls back cleanly to `linux_epoll.cpp`)
- Android Bionic requires `ASAN_OPTIONS=detect_leaks=0` in `CTest` for `asan` preset and `sched_setaffinity(gettid(), ...)` instead of `pthread_setaffinity_np` in `detail_affinity.cpp`.

## 4. Standard Local Verification Commands

```bash
# Configure, build & test dev preset (Debug + strict warnings)
cmake --preset dev
cmake --build --preset dev
ctest --preset dev --output-on-failure

# Release, ASan+UBSan, and target-scoped -fno-exceptions presets
cmake --preset release && cmake --build --preset release && ctest --preset release --output-on-failure
cmake --preset asan && cmake --build --preset asan && ctest --preset asan --output-on-failure
cmake --preset no-except && cmake --build --preset no-except && ctest --preset no-except --output-on-failure

# Shared-library verification
cmake -B build/release-shared -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON -DMTHREAD_WERROR=ON
cmake --build build/release-shared
ctest --test-dir build/release-shared --output-on-failure

# Formatting & clang-tidy (always build BMIs before clang-tidy)
clang-format --dry-run --Werror include/mthread/macros.hpp src/mthread/mthread.cpp src/mthread/core/core.cppm src/mthread/core/core.cpp tests/unit/test_bootstrap.cpp tests/unit/test_no_except_parity.cpp
clang-tidy --warnings-as-errors='*' -p build/dev src/mthread/core/core.cpp src/mthread/mthread.cpp tests/unit/test_bootstrap.cpp
```
