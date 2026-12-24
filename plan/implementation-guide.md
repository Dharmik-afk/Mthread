# Mthread Implementation & Verification Guide

## 1. CMake 4.5+ & Module Build Rules

- **Generator**: `Ninja` or `Ninja Multi-Config` only (`StdModuleConfig.cmake` rejects non-Ninja generators because Visual Studio generators do not build BMIs for `import std;`).
- **CMake 4.5 `import std;` Discovery**: CMake 4.5 does **not** use a `CXX_MODULE_STD` target property; `import std;` activates automatically via `CMAKE_CXX_STANDARD 23`, `CMAKE_CXX_SCAN_FOR_MODULES ON`, and `target_compile_features(... PUBLIC cxx_std_23)`. `StdModuleConfig.cmake` validates `CMAKE_CXX_COMPILER_IMPORT_STD` / `CMAKE_CXX_STDLIB_MODULES_JSON` and minimum compiler versions (`Clang >= 19.1`, `GCC >= 15` Linux / `>= 16` macOS, `MSVC >= 19.36`).
- **Shared Libraries (`BUILD_SHARED_LIBS=ON`)**: Sub-module targets omit hardcoded `STATIC`/`SHARED` and apply per-target visibility definitions (`MTHREAD_<MOD>_EXPORTS` private, `MTHREAD_<MOD>_SHARED` public via `$<TARGET_PROPERTY:TYPE>`) alongside `CXX_VISIBILITY_PRESET hidden` and `VISIBILITY_INLINES_HIDDEN ON`. All non-template, non-`constexpr` functions defined inside `.cppm` class bodies must carry explicit `inline` to avoid hidden-visibility linker errors.
- **Generated Files `BASE_DIRS`**: Configured files (`generated/include/mthread/version.hpp`, `generated/src/mthread/mthread.cppm`) must explicitly list `${MTHREAD_GENERATED_INCLUDE_DIR}` and `${MTHREAD_GENERATED_SRC_DIR}` in `FILE_SET` `BASE_DIRS` for CMake 4.5 and `install(EXPORT ...)` compatibility.

## 2. Testing, `-fno-exceptions` & RTTI Boundary Rules

- **Test Runner**: Uses [Mtest](https://github.com/Dharmik-afk/Mtest.git) via `find_package(mtest CONFIG QUIET)` with pinned `FetchContent` fallback (`GIT_TAG afd971dbb1d76555fce69b404b3416c6600fa098f3118f044eb482fe630afd84`, `FETCHCONTENT_UPDATES_DISCONNECTED ON`, and `FETCHCONTENT_SOURCE_DIR_MTEST` offline override).
- **Per-Target `-fno-exceptions` & `-fno-rtti`**: `MTHREAD_NO_EXCEPTIONS=ON` attaches `-fno-exceptions -fno-rtti` (MSVC `/EHs-c- /GR-`) **only** to `mthread_*` targets, `mthread_test_no_except_parity`, and `tests/compile_fail/` targets (`PRIVATE`), never globally, so `mtest` remains unaffected.
- **Cross-RTTI Interface Rule**: Because `mtest` executables compile with RTTI enabled while `mthread_*` libraries build with `-fno-rtti` under `MTHREAD_NO_EXCEPTIONS=ON`, shared/type-erased abstractions (`unique_fn` ops table, non-polymorphic `task_shared_base`, opaque pimpl states) never expose `virtual` vtables or `typeinfo` across module boundaries.
- **External BMI Warnings**: `mthread_apply_warnings(... NO_WERROR)` keeps `-Werror` off on test targets that import external `mtest` modules while keeping `-Werror` strict on all `mthread_*` libraries, `mthread_test_no_except_parity`, and `tests/compile_fail/` targets.

## 3. Verified Local Toolchain Findings (`aarch64-unknown-linux-android24`)

Observed with `Clang 21.1.8`, `libc++ 21`, `CMake 4.5.2`, `Ninja 1.13.2`:
- `MTHREAD_HAS_STD_MDSPAN = 1` (`std::mdspan` supported)
- `MTHREAD_HAS_STD_MOVE_ONLY_FUNCTION = 0` (`mthread::core::detail::unique_fn` provides portable move-only 48B SBO callables without `std::move_only_function`)
- `MTHREAD_HAS_STD_STACKTRACE = 0` (stub/fallback required in future `mthread.diag:stacktrace`)
- `std::format` and `std::expected` compile and run cleanly under `-fno-exceptions -fno-rtti` when `formatter::parse` avoids `throw` expressions (`return ctx.begin()` delegates format-spec validation to `std::format` `consteval` checks).
- `sys/epoll.h` found; `liburing.h` and `numa.h` absent.
- Android Bionic requires `ASAN_OPTIONS=detect_leaks=0` in `CTest` for `asan` preset and saturating/capped `wait_until` slices (`<= 24h`) to prevent `pthread_cond_timedwait` `EINVAL` on far-future deadlines.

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

# Shared-library, diagnostics-disabled, and install verification
cmake -B build/release-shared -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON -DMTHREAD_WERROR=ON
cmake --build build/release-shared && ctest --test-dir build/release-shared --output-on-failure

cmake -B build/no-diag -G Ninja -DMTHREAD_ENABLE_DIAG=OFF -DMTHREAD_WERROR=ON
cmake --build build/no-diag && ctest --test-dir build/no-diag --output-on-failure

cmake --install build/dev --prefix build/install-test

# Formatting, cache-line / module hygiene audit & clang-tidy (build BMIs first)
find src include tests -type f \( -name '*.cpp' -o -name '*.cppm' -o -name '*.hpp' \) \
  | xargs clang-format --dry-run --Werror
python3 scripts/check_cache_lines.py
clang-tidy --warnings-as-errors='*' -p build/dev \
  src/mthread/core/core.cpp \
  src/mthread/core/detail_arch.cpp \
  src/mthread/core/stop.cpp \
  src/mthread/sync/sync.cpp \
  src/mthread/exec/os_thread.cpp \
  src/mthread/exec/exec.cpp \
  src/mthread/diag/diag.cpp \
  src/mthread/mthread.cpp \
  tests/unit/test_bootstrap.cpp \
  tests/unit/test_layout.cpp \
  tests/unit/test_core.cpp \
  tests/unit/test_sync.cpp \
  tests/unit/test_exec.cpp \
  tests/unit/test_death.cpp \
  tests/unit/test_update_example.cpp
clang-tidy --warnings-as-errors='*' -p build/no-except tests/unit/test_no_except_parity.cpp
```
