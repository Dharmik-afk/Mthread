# AGENTS.md

Guidance for AI coding agents and contributors working in **Mthread (`mthread`)** — a C++23 modules-first (`import std;`) multithreading, structured concurrency, synchronization, and async I/O library built with **CMake 4.5+** and **Ninja**.

## Project Overview & Authorities

- **Current Status:** `v0.0.2` (Core Foundations: `mthread.core` and `mthread.diag:formatters`), licensed under Apache-2.0 WITH LLVM-exception ([LICENSE](LICENSE)).
- **Single Sources of Truth:**
  - [VERSION](VERSION) — canonical SemVer `MAJOR.MINOR.PATCH` string (`CMAKE_CONFIGURE_DEPENDS`).
  - [plan/roadmap.md](plan/roadmap.md) — `v0.0.1`–`v1.0.0` milestones, deliverables, exit gates, and mandatory promotion gates.
  - [plan/architecture.md](plan/architecture.md) — full target repository tree, subsystem rationale, and architectural micro-details.
  - [plan/implementation-guide.md](plan/implementation-guide.md) — CMake 4.5+ module rules, `Mtest` / `-fno-exceptions` rules, and local toolchain probe findings.
  - [CONTRIBUTING.md](CONTRIBUTING.md) — module/header hygiene rules and formatting/linting workflow.
  - [README.md](README.md) — user-facing overview and quick build instructions.

> **Current State (`v0.0.2`) vs. Planned Roadmap (`v0.0.3`–`v1.0.0`):**
> `mthread.core` (all foundational partitions), `mthread.diag:formatters` (`mthread.diag`), the umbrella `mthread` module, macro headers, CMake build modules, layout/unit/no-except/compile-fail suites, and `scripts/check_cache_lines.py` exist in the repository today. Subsystems such as `mthread.diag:stacktrace` / `deadlock` / `metrics`, `mthread.memory`, `mthread.sync`, `mthread.exec`, `mthread.coro`, `mthread.sim`, `mthread.io`, `mthread.sim.io`, `mthread.par`, `specs/`, `tools/`, `benchmarks/`, and `examples/` are **planned** in [plan/](plan/README.md) and do not exist in the working tree yet. Always check disk before referencing planned files or targets.

---

## Build, Test, Lint & Install Commands

All builds require **CMake >= 4.5**, a **Ninja** generator (`Ninja` or `Ninja Multi-Config`), and a C++23 compiler with `import std;` support (`Clang >= 19.1`, `GCC >= 15` Linux / `>= 16` macOS, or `MSVC >= 19.36`).

### CMake Presets ([CMakePresets.json](CMakePresets.json))

```bash
# Dev (Debug + MTHREAD_WERROR=ON)
cmake --preset dev
cmake --build --preset dev
ctest --preset dev --output-on-failure

# Release, ASan+UBSan, and target-scoped -fno-exceptions -fno-rtti
cmake --preset release && cmake --build --preset release && ctest --preset release --output-on-failure
cmake --preset asan && cmake --build --preset asan && ctest --preset asan --output-on-failure
cmake --preset no-except && cmake --build --preset no-except && ctest --preset no-except --output-on-failure

# ThreadSanitizer (requires host TSan runtime; CI passes tsan.supp)
cmake --preset tsan && cmake --build --preset tsan
TSAN_OPTIONS="suppressions=${PWD}/tsan.supp" ctest --preset tsan --output-on-failure

# Optional non-test build presets (for future fuzz/bench milestones)
cmake --preset fuzz && cmake --build --preset fuzz
cmake --preset bench && cmake --build --preset bench
```

### Shared-Library & Install Verification

```bash
# Shared library build (BUILD_SHARED_LIBS=ON + -Werror)
cmake -B build/release-shared -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_SHARED_LIBS=ON \
  -DMTHREAD_WERROR=ON
cmake --build build/release-shared
ctest --test-dir build/release-shared --output-on-failure

# Verify package install exports (MthreadConfig.cmake, headers, cxx-modules)
cmake --install build/dev --prefix build/install-test
```

### Toolchain & Offline Overrides

- **`import std;` manifest fallback:** If CMake fails to detect `CMAKE_CXX_COMPILER_IMPORT_STD`, pass `-DCMAKE_CXX_STDLIB_MODULES_JSON=/path/to/libc++.modules.json` (or `libstdc++.modules.json`).
- **Offline `Mtest` override:** [tests/CMakeLists.txt](tests/CMakeLists.txt) checks `find_package(mtest CONFIG QUIET)` and falls back to pinned `FetchContent` (`GIT_TAG afd971dbb1d76555fce69b404b3416c6600fa098f3118f044eb482fe630afd84`, `FETCHCONTENT_UPDATES_DISCONNECTED ON`). In offline environments without installed `mtest`, pass `-DFETCHCONTENT_SOURCE_DIR_MTEST=/path/to/Mtest` (or `-Dmtest_DIR=...`).

### Formatting & `clang-tidy`

```bash
# Check formatting across the repository (.clang-format)
find src include tests -type f \( -name '*.cpp' -o -name '*.cppm' -o -name '*.hpp' \) \
  | xargs clang-format --dry-run --Werror

# Build module BMIs BEFORE running clang-tidy
cmake --preset dev
cmake --build --preset dev
clang-tidy --warnings-as-errors='*' -p build/dev \
  src/mthread/core/core.cpp \
  src/mthread/core/detail_arch.cpp \
  src/mthread/core/stop_token.cpp \
  src/mthread/core/context.cpp \
  src/mthread/diag/diag.cpp \
  src/mthread/mthread.cpp \
  tests/unit/test_bootstrap.cpp \
  tests/unit/test_layout.cpp \
  tests/unit/test_core.cpp
clang-tidy --warnings-as-errors='*' -p build/no-except tests/unit/test_no_except_parity.cpp
```

### Verified Host Probe Notes (`aarch64-unknown-linux-android24`)

Observed with Clang `21.1.8` (`libc++`), CMake `4.5.2`, Ninja `1.13.2`:
- Feature probes ([cmake/FeatureOptions.cmake](cmake/FeatureOptions.cmake)): `MTHREAD_HAS_STD_MDSPAN=1`, `MTHREAD_HAS_STD_MOVE_ONLY_FUNCTION=0`, `MTHREAD_HAS_STD_STACKTRACE=0`.
- Platform probes ([cmake/PlatformBackends.cmake](cmake/PlatformBackends.cmake)): `MTHREAD_HAS_EPOLL=1`, `MTHREAD_HAS_LIBURING=0`, `MTHREAD_HAS_LIBNUMA=0`.
- Android Bionic behavior: [cmake/Sanitizers.cmake](cmake/Sanitizers.cmake) automatically sets `ASAN_OPTIONS=detect_leaks=0` in `MTHREAD_TEST_ENV` because Bionic lacks out-of-the-box LeakSanitizer; `tsan` / `fuzz` presets may fail toolchain compile/link probes on hosts lacking those sanitizer runtimes; future thread-affinity code must use `sched_setaffinity(gettid(), ...)` on Android rather than `pthread_setaffinity_np`.

---

## Repository Layout & Module Architecture

### Current Repository Map (`v0.0.2`)

| Path | Role |
| :--- | :--- |
| `VERSION` | Single SemVer source of truth (`0.0.2`) validated by `CMakeLists.txt`. |
| `CMakeLists.txt` | Top-level CMake 4.5+ config, `mthread_configure_submodule()`, `mthread_core` (`mthread::core`), `mthread_diag` (`mthread::diag`), `mthread` (`mthread::mthread`), and `MTHREAD_INSTALL` rules. |
| `CMakePresets.json` | Ninja presets: `dev`, `release`, `asan`, `tsan`, `no-except`, `fuzz`, `bench`. |
| `cmake/StdModuleConfig.cmake` | Enforces Ninja generator, minimum Clang/GCC/MSVC versions, and `import std;` discovery. |
| `cmake/FeatureOptions.cmake` | Build options (`MTHREAD_NO_EXCEPTIONS`, `MTHREAD_ENABLE_IO`, `MTHREAD_ENABLE_DIAG`, `MTHREAD_BUILD_TESTS`, `MTHREAD_BUILD_EXAMPLES`, `MTHREAD_BUILD_BENCHMARKS`, `MTHREAD_INSTALL`, `MTHREAD_WERROR`), C++23 library probes, visibility, and target-scoped `-fno-exceptions -fno-rtti`. |
| `cmake/CompilerWarnings.cmake` | Implements `mthread_apply_warnings(target [NO_WERROR])` (`-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wnon-virtual-dtor` / `/W4 /permissive-`). |
| `cmake/Sanitizers.cmake` | Configures `MTHREAD_SANITIZER` (`None`, `ASanUBSan`, `TSan`, `MSan`, `LibFuzzer`), Android `ASAN_OPTIONS=detect_leaks=0`, and `mthread_apply_sanitizers()`. |
| `cmake/PlatformBackends.cmake` | Probes `sys/epoll.h`, `liburing.h` + `uring`, `numa.h` + `numa`, `sys/event.h`, and `winsock2.h`. |
| `cmake/MthreadConfig.cmake.in` | Relocatable package template exporting `MthreadTargets.cmake` (`mthread::core`, `mthread::diag`, `mthread::mthread`). |
| `include/mthread/macros.hpp` | Macro-only header: `MTHREAD_*_API` visibility macros, `MTHREAD_ASSERT`, `MTHREAD_CO_TRY`, `MTHREAD_CO_TRY_VOID` (zero standard/OS headers). |
| `include/mthread/version.hpp.in` | Configured into `generated/include/mthread/version.hpp` (`MTHREAD_VERSION_*` `#define`s). |
| `src/mthread/core/core.cppm` | Public module `export module mthread.core;` (`version_info`, `library_version()`, re-exporting `:cache_line`, `:intrusive`, `:result`, `:stop_token`, `:clock`, `:context`, `:concepts`). |
| `src/mthread/core/detail_cache_line.cppm` & `detail_arch.cpp` | `cache_line_size`, `cache_aligned<T>`, `cpu_pause()`, `cpu_yield()`, `on_assert_fail()`, and GMF arch intrinsics. |
| `src/mthread/core/detail_intrusive.cppm` | `mthread::core::detail` intrusive `spin_backoff`, `intrusive_slist`, and `intrusive_dlist`. |
| `src/mthread/core/result.cppm` | 8-byte lock-free `mthread::error`, `errc`, `error_domain`, `result<T>`, `ok`/`fail`, and `#if !MTHREAD_NO_EXCEPTIONS` exception bridge. |
| `src/mthread/core/stop_token.cppm` & `stop_token.cpp` | Zero-alloc `never_stop_token`, `inplace_stop_source`, `inplace_stop_token`, `inplace_stop_callback`, `stop_callback_for_t`, `linked_stop_source`, and `std_stop_bridge`. |
| `src/mthread/core/clock.cppm` | RTTI-safe ops-table `clock_source`, `clock_source_base`, and `steady_clock()`. |
| `src/mthread/core/context.cppm` & `context.cpp` | `trace_id`, `span_id`, `task_context`, `thread_context_guard`, and `thread_cancellation_shield`. |
| `src/mthread/core/concepts.cppm` | `stop_token_like`, `operation_state`, `receiver`, `receiver_of`, `sender`, `sender_to`, `scheduler`, `awaiter`, `awaitable`, `async_stream`, and P2300 CPOs. |
| `src/mthread/core/core.cpp` | Private implementation `module mthread.core;` (`on_assert_fail`, portable `strerror_r`/`strerror_s`, `error` messaging/`error_exception`, `steady_clock()`). |
| `src/mthread/diag/diag.cppm`, `formatters.cppm`, `diag.cpp` | `export module mthread.diag;` providing `diag_abi_version()` and `std::formatter` specializations (`version_info`, `error_domain`, `errc`, `error`, `clock_source::time_point`, `inplace_stop_token`, `task_context`). |
| `src/mthread/mthread.cppm.in` | Configured into `generated/src/mthread/mthread.cppm` (`export module mthread;`, re-exports `mthread.core` and enabled `mthread.diag`). |
| `src/mthread/mthread.cpp` | Private implementation `module mthread;` defining `umbrella_abi_version()` for clean shared/DLL exports. |
| `tests/CMakeLists.txt` & `tests/compile_fail/` | Wires `mtest`, `mthread_test_bootstrap`, `mthread_test_layout`, `mthread_test_core`, `mthread_test_no_except_parity`, and negative compile-fail tests (`run_compile_fail.cmake`). |
| `tests/unit/test_bootstrap.cpp`, `test_layout.cpp`, `test_core.cpp`, `test_no_except_parity.cpp` | Unit, compile-time layout, and `-fno-exceptions -fno-rtti` zero-alloc parity suites. |
| `scripts/check_cache_lines.py` | Static cache-line layout and `.cppm` module hygiene audit script. |
| `.github/workflows/` | `ci-matrix.yml`, `ci-sanitizers.yml`, and `ci-layout-audit.yml`. |
| `.github/CODEOWNERS`, `tsan.supp`, `.clang-format`, `.clang-tidy`, `.editorconfig`, `.gitattributes`, `.gitignore`, `CHANGELOG.md`, `SECURITY.md` | Ownership, TSan suppression placeholder, formatting/lint rules, LF/indentation policies, changelog, and security reporting policy. |
| `plan/` | Authoritative roadmap, architecture blueprint, and implementation guide for `v0.0.1`–`v1.0.0`. |

### Module Dependency Topology (Implemented & Planned)

```text
[Implemented v0.0.2]
  mthread.core (mthread::core) ◀── mthread.diag (mthread::diag, optional)
                                ◀── mthread (mthread::mthread, umbrella)

[Planned Sub-Modules (see plan/architecture.md & plan/roadmap.md)]
  mthread.core
   ├── mthread.diag      (stacktrace/deadlock/metrics in v0.0.3–v0.8.0)
   ├── mthread.memory    (v0.2.0–v0.2.5)
   ├── mthread.sync      (v0.0.3–v0.3.5)
   ├── mthread.exec      (v0.1.0–v0.4.0)
   ├── mthread.coro      (v0.3.0)
   ├── mthread.sim       (v0.2.5–v0.5.0)
   ├── mthread.io        (v0.5.5–v0.6.5)
   ├── mthread.sim.io    (v0.5.5, built when MTHREAD_ENABLE_IO=ON)
   └── mthread.par       (v0.7.0)
        └── re-exported selectively by umbrella `mthread`
```

---

## Architectural & Coding Invariants

Do **not** break these rules when adding or modifying code:

1. **Strict `import std;` & `.cppm` Purity:**
   - Every `.cppm` and `.cpp` translation unit uses `import std;` exclusively. Never use `import std.compat;` or `#include` standard C/C++ headers in `.cppm` files.
   - Never place anonymous namespaces (`namespace { ... }`) in `.cppm` module interfaces; use unexported module-linkage helpers or `.cpp` implementation units to prevent subobject-linkage and ODR errors.
   - Every public sub-module above `mthread.core` must `export import mthread.core;`.
   - **Explicit `inline` in `.cppm`:** In C++20/23 module interfaces, member functions defined inside a class body are **not** implicitly `inline`. Hot non-template fast-path methods defined in-class inside `.cppm` must carry explicit `inline`.
2. **Global Module Fragment (GMF) Quarantine:**
   - `include/mthread/macros.hpp` and `include/mthread/version.hpp.in` must remain **macro-only** with zero standard library or OS `#include`s (and keep `// NOLINTBEGIN(modernize-macro-to-enum)` around `MTHREAD_VERSION_*` `#define`s).
   - Public `.cppm` interfaces may `#include <mthread/macros.hpp>` inside `module;` solely for preprocessor macros (`MTHREAD_*_API`, `MTHREAD_ASSERT`, `MTHREAD_CO_TRY`, `MTHREAD_CO_TRY_VOID`, `MTHREAD_VERSION_*`).
   - OS/platform headers (`<liburing.h>`, `<sys/epoll.h>`, `<sys/event.h>`, `<winsock2.h>`, `<pthread.h>`, `<sched.h>`, `<numa.h>`, `<intrin.h>`, `<string.h>`) belong strictly inside the GMF (`module;`) of `PRIVATE` `.cpp` implementation units.
3. **CMake 4.5+, Visibility & Shared-Library Discipline:**
   - Guard global CMake state (`CMAKE_CXX_STANDARD`, `CMAKE_CXX_STANDARD_REQUIRED`, `CMAKE_CXX_EXTENSIONS`, `CMAKE_CXX_SCAN_FOR_MODULES`, `CMAKE_EXPORT_COMPILE_COMMANDS`, `include(CTest)`) inside `if(PROJECT_IS_TOP_LEVEL)`.
   - Never use `CXX_MODULE_STD`; CMake 4.5 activates `import std;` from `cxx_std_23` + `CXX_SCAN_FOR_MODULES ON`.
   - Configure every sub-module target via `mthread_configure_submodule(target_name export_name macro_prefix)`. Never hardcode `STATIC` or `SHARED`; annotate exported symbols with the target's `MTHREAD_<MOD>_API` macro (`macros.hpp` already defines prefixes for all planned sub-modules).
   - Include generated output roots (`${MTHREAD_GENERATED_INCLUDE_DIR}`, `${MTHREAD_GENERATED_SRC_DIR}`) in `FILE_SET` `BASE_DIRS` for CMake 4.5 and `install(EXPORT ...)` compatibility.
   - Keep an exported ABI symbol in `src/mthread/mthread.cpp` (`umbrella_abi_version()`) so Windows `BUILD_SHARED_LIBS=ON` builds generate a valid import library.
   - Never hardcode Mthread's version literal outside `VERSION`.
4. **Exception-Free Parity, RTTI Boundary & Test Hygiene:**
   - Keep `MTHREAD_NO_EXCEPTIONS` (`-fno-exceptions -fno-rtti` / `/EHs-c- /GR-`) target-scoped (`PRIVATE` on `mthread_*`, `mthread_test_no_except_parity`, and `tests/compile_fail/`), never global, so `mtest` stays unaffected.
   - Keep exported extensible core interfaces (`clock_source` via `clock_source_base`) free of `virtual` + `typeinfo` so `-fno-rtti` libraries link cleanly with RTTI-enabled consumers/tests.
   - Only pass `NO_WERROR` to `mthread_apply_warnings(...)` on test executables importing external `mtest` modules; library targets and pure-Mthread parity tests keep `-Werror` active when `MTHREAD_WERROR=ON`.
   - Keep runtime library failures exception-free (`mthread::error` / `std::expected` in planned modules) and extend `tests/unit/test_no_except_parity.cpp` alongside new public APIs.
   - Call `mthread_apply_sanitizers(...)` on new test targets and propagate `MTHREAD_TEST_ENV` to CTest properties so Android Bionic runs with `ASAN_OPTIONS=detect_leaks=0`.
5. **Naming & Formatting Conventions:**
   - C++ identifiers: `small_snake_case` for namespaces (`mthread::core::detail`), types (`version_info`), functions (`library_version()`, `on_assert_fail()`), and variables; `UPPER_SNAKE_CASE` for `MTHREAD_*` macros and CMake options/definitions.
   - Formatting: follow [.clang-format](.clang-format) (LLVM base, 4-space indent, 100-column limit, `Attach` braces, left pointer/reference alignment), [.editorconfig](.editorconfig) (4-space indent for C++/Python/`CMakeLists.txt`; 2-space indent for `.cmake`, `.yml`, `.yaml`, `.json`, `.md`; UTF-8; LF; final newline; no trailing whitespace), and [.gitattributes](.gitattributes) (LF line endings).

---

## Promotion Gates & Agent Verification Checklist

From `v0.1.0` onward, [plan/roadmap.md](plan/roadmap.md) enforces six mandatory promotion gates before tagging: **Module Hygiene**, **Memory & Thread Safety**, **Weak-Memory Correctness**, **Exception-Free Parity**, **Cache-Line Discipline**, and **Deterministic Replay**.

Before finishing any change:
1. Run `clang-format --dry-run --Werror` across `src/`, `include/`, and `tests/`.
2. Build module BMIs (`cmake --build --preset dev`) and run `clang-tidy --warnings-as-errors='*' -p build/dev ...` on modified `.cpp` and test files.
3. Run `ctest --preset dev --output-on-failure` (plus `release`, `asan`, `no-except`, and `build/release-shared` when modifying CMake, module interfaces, macros, or runtime/concurrency behavior).
4. Verify modified `.md`/`.cmake`/`.yml`/C++ files comply with `.editorconfig` (LF endings, final newline, no trailing whitespace).
5. Synchronize [README.md](README.md), [CHANGELOG.md](CHANGELOG.md), [plan/](plan/README.md), and `AGENTS.md` whenever modules, targets, options, or commands change.
