# Mthread Implementation & Verification Guide

## 1. CMake 4.5+ & Module Build Rules

- **Generator**: `Ninja` or `Ninja Multi-Config` only (`StdModuleConfig.cmake` rejects non-Ninja generators because Visual Studio generators do not build BMIs for `import std;`).
- **CMake 4.5 `import std;` Discovery**: CMake 4.5 does **not** use a `CXX_MODULE_STD` target property; `import std;` activates automatically via `CMAKE_CXX_STANDARD 23`, `CMAKE_CXX_SCAN_FOR_MODULES ON`, and `target_compile_features(... PUBLIC cxx_std_23)`. `StdModuleConfig.cmake` validates `CMAKE_CXX_COMPILER_IMPORT_STD` / `CMAKE_CXX_STDLIB_MODULES_JSON` and minimum compiler versions (`Clang >= 19.1`, `GCC >= 15` Linux / `>= 16` macOS, `MSVC >= 19.36`).
- **Shared Libraries (`BUILD_SHARED_LIBS=ON`)**: Sub-module targets omit hardcoded `STATIC`/`SHARED` and apply per-target visibility definitions (`MTHREAD_<MOD>_EXPORTS` private, `MTHREAD_<MOD>_SHARED` public via `$<TARGET_PROPERTY:TYPE>`) alongside `CXX_VISIBILITY_PRESET hidden` and `VISIBILITY_INLINES_HIDDEN ON`. All non-template, non-`constexpr` functions defined inside `.cppm` class bodies must carry explicit `inline` to avoid hidden-visibility linker errors. Every module with compiled exports (`time`, `fn`, `core`, `sync`, `exec`, `memory`, `coro`, `sim`, `diag`, `manager`, `mthread`) defines its `mthread::abi::*_abi_version()` anchor in a separate `.cpp` unit (avoiding `module :private;`, which GCC 15 rejects, and ensuring Windows emits `.lib` import libraries; `core_abi_version()` is planned in `v0.6.0`). `cmake/CompilerWarnings.cmake` suppresses MSVC `/W4` warnings `/wd4251`, `/wd4275`, and `/wd4324` for exported `error_exception` and intentional `cache_aligned<T>` padding.
- **Generated Files `BASE_DIRS`**: Configured files (`generated/include/mthread/version.hpp`, `generated/src/mthread/mthread.cppm`) must explicitly list `${MTHREAD_GENERATED_INCLUDE_DIR}` and `${MTHREAD_GENERATED_SRC_DIR}` in `FILE_SET` `BASE_DIRS` for CMake 4.5 and `install(EXPORT ...)` compatibility.

## 2. Testing, `-fno-exceptions` & RTTI Boundary Rules

- **Test Runner**: Uses [Mtest](https://github.com/Dharmik-afk/Mtest.git) via `find_package(mtest CONFIG QUIET)` with pinned `FetchContent` fallback (`GIT_TAG afd971dbb1d76555fce69b404b3416c6600fa098f3118f044eb482fe630afd84`, `FETCHCONTENT_UPDATES_DISCONNECTED ON`, and `FETCHCONTENT_SOURCE_DIR_MTEST` offline override).
- **Per-Target `-fno-exceptions` & `-fno-rtti`**: `MTHREAD_NO_EXCEPTIONS=ON` attaches `-fno-exceptions -fno-rtti` (MSVC `/EHs-c- /GR-`) **only** to `mthread_*` targets, `mthread_test_no_except_parity`, and `tests/compile_fail/` targets (`PRIVATE`), never globally, so `mtest` remains unaffected.
- **Cross-RTTI Interface Rule**: Because `mtest` executables compile with RTTI enabled while `mthread_*` libraries build with `-fno-rtti` under `MTHREAD_NO_EXCEPTIONS=ON`, shared/type-erased abstractions (`unique_fn` ops table, non-polymorphic `task_shared_base`, opaque pimpl states) never expose `virtual` vtables or `typeinfo` across module boundaries.
- **External BMI Warnings**: `mthread_apply_warnings(... NO_WERROR)` keeps `-Werror` off on test targets that import external `mtest` modules while keeping `-Werror` strict on all `mthread_*` libraries, `mthread_test_no_except_parity`, and `tests/compile_fail/` targets.

## 3. Verified Local Toolchain Findings (`aarch64-unknown-linux-android24`)

Observed with `Clang 21.1.8`, `libc++ 21`, `CMake 4.5.2`, `Ninja 1.13.2`:
- `MTHREAD_HAS_STD_MDSPAN = 1` (`std::mdspan` supported)
- `MTHREAD_HAS_STD_MOVE_ONLY_FUNCTION = 0` (`mthread::fn::unique_fn` in private module `mthread.fn` provides portable move-only 48B SBO callables without `std::move_only_function`)
- `MTHREAD_HAS_STD_STACKTRACE = 0` (`mthread.diag:stacktrace` uses GMF-quarantined `src/mthread/diag/stacktrace.cpp` with `_Unwind_Backtrace` + `dladdr()` on API 24+, probed via `MTHREAD_HAS_UNWIND_BACKTRACE`, with empty stub fallback; `<execinfo.h>` is unavailable on API 24)
- `std::format` and `std::expected` compile and run cleanly under `-fno-exceptions -fno-rtti` when `formatter::parse` avoids `throw` expressions (`return ctx.begin()` delegates format-spec validation to `std::format` `consteval` checks).
- `sys/epoll.h` found; `liburing.h` and `numa.h` absent.
- Android Bionic *(local-only / not CI-verified)* requires `ASAN_OPTIONS=detect_leaks=0` in `CTest` for `asan` preset and saturating/capped `wait_until` slices (`<= 24h`) to prevent `pthread_cond_timedwait` `EINVAL` on far-future deadlines. `MSan` is also **local-only / not CI-verified** (requires an MSan-instrumented C++ standard library such as custom-built `libc++`).
- CI formatting gate (`hygiene-and-sync` in `ci-layout-audit.yml`) pins **`clang-format` major version `21`** (`clang-format-21`) to match local formatting.

### CI Toolchain Notes (`9c108fa` — 4 Workflows / 16 Jobs Green)

- **SHA-256 Git Repository:** The GitHub remote uses native SHA-256 object IDs (`extensions.objectformat=sha256`), so all workflows must use `actions/checkout@v6` (or newer). Do not set global `GIT_DEFAULT_HASH: sha256` in `ci-model-check.yml`, because `MPI-SWS/genmc.git` is SHA-1.
- **Compilers & Stdlibs:** Ubuntu Clang CI jobs install **Clang 21** from `apt.llvm.org` with `libc++-21-dev`, `libclang-rt-21-dev`, and `libunwind-21-dev` (plus `/usr/lib/llvm-21/bin` on `PATH`); `fuzz-smoke` and `clang-tidy`'s `fuzz` build use `libstdc++-15-dev` (matching Ubuntu's `libclang_rt.fuzzer` ABI). The Linux GCC job runs **GCC 16** in `Release` mode. macOS uses Homebrew LLVM, and Windows uses `ilammy/msvc-dev-cmd@v1`.
- **External `Mtest` Portability:** `Mtest` (`afd971dbb...`) passes on Ubuntu Clang 21 (`dev`, `release-shared`, `asan`, `tsan`, `no-except`). macOS (`sa_handler` macro clash), Windows (POSIX-only), and Ubuntu GCC 16 (`mtest-platform_posix.cpp:159` ICE) currently pass `-DMTHREAD_BUILD_TESTS=OFF` in CI until `Mtest` is updated; standalone `tests/install_consumer/` runs on all three OS `Release Shared` jobs.
- **Static Analysis & Model Checking:** `.clang-tidy` enables `bugprone-unused-return-value.AllowCastToVoid: 'true'` for intentional `(void)` casts under `libstdc++-15`. `ci-model-check.yml` (`actions/cache@v5`) verifies both TLC specs (`specs/*.tla`) and all three GenMC `v0.20.0` (`Release`, cached install prefix, `-std=c++23`, `timeout-minutes: 10`) litmus tests (`chase_lev` bounded to 2 items × 2 thief attempts under `MTHREAD_GENMC_SINGLE_SHOT` with `<pthread.h>`, namespace-scope `ctx`, no-op `mc_yield()`, and explicit slot init).

## 4. Planned Feature Implementation Rules

- **API Conventions:** Follow the five conventions and proposed signatures in [roadmap.md](roadmap.md).
- **Sub-Module Wiring:** Configure planned targets (`memory`, `manager`, `coro`, `sim`, `io`, `sim.io`, `par`) via `mthread_configure_submodule(...)` and add each target's `MTHREAD_<MOD>_API` visibility macro in `include/mthread/macros.hpp` when its target lands (following the `MTHREAD_<MOD>_SHARED` / `MTHREAD_<MOD>_EXPORTS` pattern; keep only active-target macros in `macros.hpp`), exporting an ABI anchor symbol from each `.cpp` unit for clean Windows `BUILD_SHARED_LIBS=ON` import libraries. `MTHREAD_ENABLE_MANAGER` defaults to `ON`; manager slices composing optional modules (`sim`, `coro`, `io`, `par`) compile only when the matching `MTHREAD_ENABLE_*` flag is also `ON`.
- **`mthread.manager` Manual Parity & Boundary Rules (`v0.3.0+`):** Enforce the Manager Design Charter in [roadmap.md](roadmap.md#mthreadmanager-design-charter-decision-15): `mthread.manager` (and `mthread.sim:manager` from `v0.4.0`) imports public modules only (never `mthread.{time,fn,wait,os}` or private shared headers, enforced by `scripts/check_manager_imports.py` and `compile_fail` `manager_private_*` cases), contains zero `virtual`s, keeps `-fno-exceptions -fno-rtti` parity, ships a by-hand equivalent test (`tests/unit/test_manager_parity.cpp`, `tests/unit/test_sim_manager_parity.cpp`) alongside every capability, and must keep `-DMTHREAD_ENABLE_MANAGER=OFF` builds green. In `v0.6.0`, share `src/mthread/manager/basic_manager.hpp` as a CMake `PRIVATE` cross-target header on `mthread_manager` and `mthread_sim` (never installed/exported, matching `chase_lev.hpp` / `eventcount.hpp` / `spsc_ring.hpp` / `oneshot_ctrl.hpp`), expose public `sim_scheduler::as_coro_scheduler()` + `make_sim_task_pair<T>()`, tighten `scripts/check_manager_imports.py` to forbid `sim_detail::` and `friend class sim_manager` in `sim/manager*`, and verify Clang/GCC/MSVC `install(EXPORT)` compatibility before converting internal manager partitions to non-exported internal partitions.
- **Model-Check Hook, Allocation & Readability Guardrails (`v0.5.4` / `v0.6.0`):** Keep `eventcount::epoch_changed()` and `oneshot_ctrl::reset()` (required by `tests/model_check/` GenMC litmus tests), preserve 0 heap allocations on contended non-timed handoffs in `tests/unit/test_coro_alloc.cpp` after `waiter_detail.hpp` and `.cpp` extraction, add debug-mode lock-order assertions (`src/mthread/core/lock_order.hpp`) and the 1-page Contributor Reading Path in `CONTRIBUTING.md`, enable the **Readability & Complexity** gate (`readability-function-cognitive-complexity` in `.clang-tidy` + `.cppm` LOC/detail-leak budgets in `scripts/CheckHygiene.py`), and validate all `-DMTHREAD_ENABLE_*=OFF` toggles (`coro`, `manager`, `memory`, `sim`, `diag`).
- **Feature-Probe Gating:** Honor `cmake/FeatureOptions.cmake` and `cmake/PlatformBackends.cmake` probes — `mthread.diag:stacktrace` *(implemented in `v0.2.0`)* uses `std::stacktrace` when `MTHREAD_HAS_STD_STACKTRACE == 1`, GMF-quarantined platform unwind (`_Unwind_Backtrace` + `dladdr()` when `MTHREAD_HAS_UNWIND_BACKTRACE == 1`, or `CaptureStackBackTrace` on Windows) otherwise, and an empty stub fallback, exposing `stacktrace::is_supported()`. Gate planned `mthread.par:mdspan` (`v0.8.0`) on `MTHREAD_HAS_STD_MDSPAN`.
- **Mandatory Test Extensions:** Alongside every new public primitive, extend `tests/unit/test_no_except_parity.cpp`, `tests/unit/test_layout.cpp` (for aligned/lock-free types), `tests/unit/test_death.cpp` (for new `MTHREAD_REQUIRE` contracts), and `tests/compile_fail/compile_fail_cases.cpp` (for move-only, `[[nodiscard]]`, and reference-return rules); for `mthread.manager` slices, also extend `tests/unit/test_manager_parity.cpp` and verify `-DMTHREAD_ENABLE_MANAGER=OFF`.

## 5. Standard Local Verification Commands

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

# Unified verification runner (replaces manual multi-preset loops; logs in build/.verify-logs/)
python3 scripts/Verify.py --quick
python3 scripts/Verify.py --full          # includes release-shared, no-diag, install & examples
python3 scripts/Verify.py --status        # read-only repo, build-dir & toolchain summary

# Formatting/text hygiene (clang-format major version 21), version sync, cache-line / module audit & parallel clang-tidy (build BMIs first)
python3 scripts/CheckHygiene.py
python3 scripts/CheckVersionSync.py
python3 scripts/CheckCacheLines.py
python3 scripts/RunTidy.py --changed      # or omit --changed for all git ls-files .cpp/.cc/.cxx units (excluding compile_fail/, install_consumer/, and .cppm)

# build/compile_commands.json tracks dev by default (MTHREAD_UPDATE_COMPILE_COMMANDS=ON in dev preset only).
# Pass -DMTHREAD_UPDATE_COMPILE_COMMANDS=ON when configuring another preset if you want to repoint it.
```
