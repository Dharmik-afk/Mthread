# Changelog

All notable changes to Mthread are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.1.0] - 2026-12-23

Bumped `VERSION` to `0.1.0` for the reworked public API, synchronization primitives, worker pool execution engine, and buildable C++23 module examples.

### Changed
- Replaced the `v0.0.2-alpha` low-level core surface (`error_domain`, `inplace_stop_source`, `clock_source`, `task_context`, `concepts`) with the reworked ergonomic public API across C++23 modules (`import std;`):
  - `mthread.core`: `:time` (`clock`, `duration`, `time_point`), `:result` (1-byte `errc` / `error`, `result<T>`, `ok`/`fail`, optional `error_exception`), `:unique_fn` (RTTI-safe move-only 48B SBO callable wrapper), and `:stop` (`stop_source`, `stop_token`, `stop_hook`, `wait_options`).
  - `mthread.sync`: `:lock` (`lock`, `lock_guard`, `make_lock()`), `:limit` (`limit`, `limit_guard`, `make_limit()`), `:queue` (`queue<T>`, `make_queue<T>()`), and `:event` (`event`, `make_event()`).
  - `mthread.exec`: `:task` (`task_state`, `is_final()`, `task<T>`, `run()`), `:worker_pool` (`pool_state`, `priority` with aging, `worker_pool`, `workers()`, `run_after()`, `run_at()`, `run_every()`, `close()`, `stop()`).
  - `mthread.diag:formatters`: `std::formatter` specializations updated for `version_info`, `errc`, `error`, `time_point`, `stop_token`, `task_state`, `pool_state`, and `priority`.
  - Fixed concurrency, lifetime, and type-support edge cases: non-final state maintenance across `run_every` ticks, cancelling queued repeating tasks on `worker_pool::close()`, releasing cancelled tasks outside `pool_shared::mtx`, worker-thread ID tracking across concurrent shutdowns, `pool_lifetime` handle/thread cycle break, joining standalone `owned_thread` in `stop_and_wait_on_release()` before capture teardown, generation-counted `event::set()` wakeups across rapid `set()`/`reset()`, RTTI-safe non-polymorphic `task_shared_base`, move-only callables/args/results in `run`/`worker_pool`/`stop_token`/`queue<T>`, and non-default-constructible `T` in `task<T>` and `queue<T>`.
  - Updated unit, layout, `-fno-exceptions -fno-rtti` parity, and compile-fail tests (`test_core.cpp`, `test_sync.cpp`, `test_exec.cpp`, `test_layout.cpp`, `test_no_except_parity.cpp`, `compile_fail_cases.cpp`) and `scripts/check_cache_lines.py`.

### Added
- Buildable C++23 module examples in `examples/` (`01_tasks_and_cancellation.cpp`, `02_worker_pool.cpp`, `03_sync_primitives.cpp`, `04_producer_consumer_queue.cpp`) wired into `CMakeLists.txt` via `MTHREAD_BUILD_EXAMPLES`.

## [0.0.2-alpha] - 2026-12-23

Prerelease tag `v0.0.2-alpha` (`VERSION` remains `0.0.2` per strict SemVer `MAJOR.MINOR.PATCH` CMake rules).

### Added
- `mthread.core` foundational partitions, `mthread.diag:formatters`, `MTHREAD_CO_TRY_VOID`, layout/parity/compile-fail suites, and `scripts/check_cache_lines.py`.

## [0.0.1] - 2026-12-23

### Added
- Root `VERSION` single source of truth (`0.0.1`) and repository hygiene files (`.gitignore`, `.gitattributes`, `.editorconfig`, `.clang-format`, `.clang-tidy`, `LICENSE`, `CONTRIBUTING.md`, `SECURITY.md`, `tsan.supp`).
- CMake 4.5+ Ninja-only module build system (`CMakeLists.txt`, `CMakePresets.json`, `cmake/` modules).
- Macro-only `include/mthread/macros.hpp` and configured `version.hpp`.
- Bootstrap `mthread.core` and umbrella `mthread` C++23 modules (`import std;`).
- Mtest + CTest bootstrap verification and GitHub Actions `ci-matrix.yml` / `ci-sanitizers.yml` workflows.
