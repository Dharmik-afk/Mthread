# Changelog

All notable changes to Mthread are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.0.2-alpha] - 2026-12-23

Prerelease tag `v0.0.2-alpha` (`VERSION` remains `0.0.2` per strict SemVer `MAJOR.MINOR.PATCH` CMake rules).

### Added
- `mthread.core` foundational partitions:
  - `:cache_line` (`cache_line_size`, `cache_aligned<T>`, `cpu_pause()`, `cpu_yield()` via `detail_arch.cpp`, `on_assert_fail()`).
  - `:intrusive` (`spin_backoff`, `intrusive_slist`, `intrusive_dlist`, `noop_callback` in `mthread::core::detail`).
  - `:result` (8-byte lock-free `mthread::error`, `errc`, `error_domain`, `result<T>`, `ok`/`fail`, `from_errno`/`from_system`, non-aliasing `format_message`/`message`, and `#if !MTHREAD_NO_EXCEPTIONS` `error_exception`, `value_or_throw`, `error_from_current_exception`).
  - `:stop_token` (`never_stop_token`, `inplace_stop_source`, `inplace_stop_token`, `inplace_stop_callback`, `stop_callback_for_t`, `linked_stop_source`, `std_stop_bridge`).
  - `:clock` (RTTI-safe ops-table `clock_source`, `clock_source_base<Derived, IsVirtual>`, and `steady_clock()`).
  - `:context` (`trace_id`, `span_id`, `task_context_settings`, immutable `task_context`, `thread_context_guard`, `thread_cancellation_shield`).
  - `:concepts` (`stop_token_like`, `operation_state`, `receiver`, `receiver_of`, `sender`, `sender_to`, `scheduler`, `awaiter`, `awaitable`, `async_stream`, and P2300 CPOs).
- `MTHREAD_CO_TRY_VOID(expr)` macro in `include/mthread/macros.hpp`.
- `mthread.diag` (`mthread::diag`) module with `:formatters` (`std::formatter` specializations for `version_info`, `error_domain`, `errc`, `error`, `clock_source::time_point`, `inplace_stop_token`, and `task_context`) and `diag.cpp`, conditionally re-exported by umbrella `mthread` when `MTHREAD_ENABLE_DIAG=ON`.
- Layout, unit, exception-free zero-allocation parity, and negative compile-fail suites (`tests/unit/test_layout.cpp`, `tests/unit/test_core.cpp`, `tests/unit/test_no_except_parity.cpp`, `tests/compile_fail/`).
- Static cache-line and module hygiene audit script (`scripts/check_cache_lines.py`) and CI workflow (`.github/workflows/ci-layout-audit.yml`).

## [0.0.1] - 2026-12-23

### Added
- Root `VERSION` single source of truth (`0.0.1`) and repository hygiene files (`.gitignore`, `.gitattributes`, `.editorconfig`, `.clang-format`, `.clang-tidy`, `LICENSE`, `CONTRIBUTING.md`, `SECURITY.md`, `tsan.supp`).
- CMake 4.5+ Ninja-only module build system (`CMakeLists.txt`, `CMakePresets.json`, `cmake/` modules).
- Macro-only `include/mthread/macros.hpp` and configured `version.hpp`.
- Bootstrap `mthread.core` and umbrella `mthread` C++23 modules (`import std;`).
- Mtest + CTest bootstrap verification and GitHub Actions `ci-matrix.yml` / `ci-sanitizers.yml` workflows.
