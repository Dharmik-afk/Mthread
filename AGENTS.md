# AGENTS.md

Guidance for AI coding agents and contributors working in **Mthread (`mthread`)** — a C++23 modules-first (`import std;`) multithreading, cooperative cancellation, synchronization, and worker pool library built with **CMake 4.5+** and **Ninja**.

## Project Overview & Authorities

- **Current Status:** `v0.5.2` (`VERSION` `0.5.2` — Wave 3 patch: intrusive strong/weak refcounts for `async_scope_state` TSan fix, `MTHREAD_REQUIRE` guard for `clang-tidy` `bugprone-unchecked-optional-access`, `main`/`dev` branch workflow with Repository Rulesets, and fast `dev` CI presets keeping all 16/16 checks on `main`; prior `v0.5.1` tagged at `c652990`, `v0.5.0` at `78738c3`, `v0.4.0` at `67aa3e8`, and `v0.3.0` at `b8ad436`), licensed under Apache-2.0 WITH LLVM-exception ([LICENSE](LICENSE)).
- **Single Sources of Truth:**
  - [VERSION](VERSION) — canonical SemVer `MAJOR.MINOR.PATCH` string (`CMAKE_CONFIGURE_DEPENDS`).
  - [plan/roadmap.md](plan/roadmap.md) — `v0.0.1`–`v1.0.0` milestones, deliverables, exit gates, and progressive promotion gates.
  - [plan/architecture.md](plan/architecture.md) — repository tree, subsystem rationale, and architectural micro-details.
  - [plan/implementation-guide.md](plan/implementation-guide.md) — CMake 4.5+ module rules, `Mtest` / `-fno-exceptions` rules, and local toolchain probe findings.
  - [CONTRIBUTING.md](CONTRIBUTING.md) — module/header hygiene rules and formatting/linting workflow.
  - [README.md](README.md) — user-facing overview and quick build instructions.

> **Current State (`v0.5.2` / `VERSION` `0.5.2`) vs. Planned Roadmap (`v0.6.0`–`v1.0.0`):**
> `mthread.core`, `mthread.sync`, `mthread.exec`, `mthread.memory`, `mthread.coro`, `mthread.sim` (incl. M3–M4), `mthread.diag:{stacktrace,formatters}` (`mthread.diag`), `mthread.manager` (M1–M2, M4), the umbrella `mthread` module, macro headers, CMake build modules, `examples/01`–`08` (plus `examples/README.md`), `benchmarks/bench_{pool_scaling,latency_contention}.cpp`, `specs/{chase_lev_deque,eventcount,async_scope_teardown}.tla`, `tests/{model_check,fuzz,sim,install_consumer}/`, layout/unit/parity/alloc/no-except/compile-fail suites, and `scripts/` (`Verify.py`, `RunTidy.py`, `RunModelCheck.py`, `CheckHygiene.py`, `CheckVersionSync.py`, `CheckCacheLines.py`, `check_manager_imports.py`) exist in the repository today. Subsystems such as `mthread.diag:deadlock` / `metrics`, `mthread.io`, `mthread.sim.io`, `mthread.par`, and `tools/` are **planned** in [plan/](plan/README.md) and do not exist in the working tree yet. Always check disk before referencing planned files or targets.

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

# Optional fuzz/bench build presets (fuzz compiles tests/fuzz/ via MTHREAD_BUILD_FUZZ=ON)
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

### Automation Scripts (`scripts/`), Formatting & `clang-tidy`

Prefer the repository Python scripts over hand-typed loops or file lists (all scripts are read-only by default, anchor paths to the repo root, and exit `0` pass / `1` check failure / `2` missing tool or unsafe state):

```bash
# Read-only repo, build-dir, and toolchain status
python3 scripts/Verify.py --status

# Quick (dev) or full (dev, release, asan, no-except, release-shared, no-diag, install, examples)
python3 scripts/Verify.py --quick
python3 scripts/Verify.py --full          # Logs saved under build/.verify-logs/
python3 scripts/Verify.py --full --tsan   # TSan auto-skips on Android/Bionic unless --force-tsan

# Text hygiene (.editorconfig) + clang-format (--fix applies changes; supports --dry-run)
python3 scripts/CheckHygiene.py
python3 scripts/CheckHygiene.py --fix --dry-run

# Version synchronization across VERSION, AGENTS.md, README.md, CHANGELOG.md, and plan/
python3 scripts/CheckVersionSync.py

# Cache-line & .cppm module hygiene audit
python3 scripts/CheckCacheLines.py

# Build module BMIs BEFORE running clang-tidy (auto-discovers tracked .cpp/.cc/.cxx units via git ls-files,
# excluding compile_fail/, install_consumer/, and .cppm; routes dev/no-except/bench/fuzz,
# applies --warnings-as-errors='*' by default)
python3 scripts/RunTidy.py --changed
python3 scripts/RunTidy.py                # Full run across src/, tests/unit/, and examples/
```

### Verified Host Probe Notes (`aarch64-unknown-linux-android24`)

Observed with Clang `21.1.8` (`libc++`), CMake `4.5.2`, Ninja `1.13.2`:
- Feature probes ([cmake/FeatureOptions.cmake](cmake/FeatureOptions.cmake)): `MTHREAD_HAS_STD_MDSPAN=1`, `MTHREAD_HAS_STD_MOVE_ONLY_FUNCTION=0`, `MTHREAD_HAS_STD_STACKTRACE=0`.
- Platform probes ([cmake/PlatformBackends.cmake](cmake/PlatformBackends.cmake)): `MTHREAD_HAS_EPOLL=1`, `MTHREAD_HAS_LIBURING=0`, `MTHREAD_HAS_LIBNUMA=0`.
- Android Bionic behavior *(local-only / not CI-verified)*: [cmake/Sanitizers.cmake](cmake/Sanitizers.cmake) automatically sets `ASAN_OPTIONS=detect_leaks=0` in `MTHREAD_TEST_ENV` because Bionic lacks out-of-the-box LeakSanitizer; `MSan` is also **local-only / not CI-verified** (requires an MSan-instrumented `libc++`); `tsan` / `fuzz` presets may fail toolchain compile/link probes on hosts lacking those sanitizer runtimes; `wait_until` timeouts saturate and sleep in `<= 24h` slices to avoid Bionic `pthread_cond_timedwait` `EINVAL`.
- Formatting version: `CheckHygiene.py` CI gate (`hygiene-and-sync` in `ci-layout-audit.yml`) pins **`clang-format` major version `21`** (`clang-format-21`).

---

## Repository Source Inventory (Ordered by Importance)

Every tracked source, build, test, example, script, CI, and documentation file in the repository is listed below, ranked from highest architectural impact (**Tier 1**) to supporting metadata (**Tier 6**).

### Tier 1 — Critical Build Root, Core Vocabulary & Execution Spine

Changes here affect the entire module graph, ABI stability, cancellation semantics, or scheduler correctness.

| File | Importance | Description |
| :--- | :--- | :--- |
| `CMakeLists.txt` | Critical | Top-level CMake 4.5+ build definition: reads `VERSION`, guards top-level C++23 module scanning, configures `mthread_configure_submodule()` (configure-time `*_SHARED`), defines private support targets `mthread_time`/`mthread_fn`/`mthread_wait`/`mthread_os`, public `mthread_core`/`mthread_sync`/`mthread_exec`/optional `mthread_memory`/`mthread_coro`/`mthread_sim`/`mthread_diag`/optional leaf `mthread_manager`, umbrella `mthread`, wires `tests/`/`examples/`/`benchmarks/`, and exports `MthreadTargets.cmake`. |
| `VERSION` | Critical | Single canonical SemVer (`0.5.2`) source of truth tracked via `CMAKE_CONFIGURE_DEPENDS` to drive `PROJECT_VERSION` and `version.hpp`. |
| `include/mthread/macros.hpp` | Critical | Macro-only public header (zero std/OS headers) defining active-target DLL visibility macros (`MTHREAD_*_API`, including `MTHREAD_TIME_API`, `MTHREAD_FN_API`, `MTHREAD_WAIT_API`, `MTHREAD_OS_API`, `MTHREAD_MEMORY_API`, `MTHREAD_CORO_API`, `MTHREAD_SIM_API`, and `MTHREAD_MANAGER_API`), `extern "C" mthread_on_assert_fail`, `MTHREAD_ASSERT`, `MTHREAD_REQUIRE` (always-on), `MTHREAD_CO_TRY`, and `MTHREAD_CO_TRY_VOID`. |
| `src/mthread/core/result.cppm` | Critical | Module partition `mthread.core:result`: 1-byte lock-free `errc` (incl. `resource_exhausted`, `would_block`) and `error` (`code()`, `operator==(error, errc)`), `result<T>` (`std::expected<T, error>`), `ok`/`fail` helpers (`MTHREAD_REQUIRE` against `errc::ok` when `!consteval`), `std::formatter<errc/error>`, and `#if !MTHREAD_NO_EXCEPTIONS` helpers. |
| `src/mthread/core/stop.cppm` | Critical | Module partition `mthread.core:stop`: public `stop_source` (`request_stop() -> bool`, `stop_requested()`, cycle-free `link(const stop_token&)`), copyable `stop_token` (`.requested()`, `.sleep(deadline)`, `.check()`, `.on_request()`, `.on_request_weak(weak_ptr<T>, fn(T&))`), and movable RAII `stop_hook` (private module-linkage `stop_state` / `register_stop_callback`). |
| `src/mthread/core/stop.cpp` | Critical | Out-of-line pimpl `stop_state` state machine (`mtx`/`cv`, serialized callback execution, cycle-free weak `linked_children` forwarding with expired-entry pruning, cross-callback-safe `unregister_callback`, 24h-capped `sleep_until`) and `MTHREAD_CORE_API` methods for `stop_source`, `stop_token`, and `stop_hook`. |
| `src/mthread/core/core.cppm` | Critical | Primary module interface `export module mthread.core;` exporting `version_info` / `library_version()` and re-exporting `:cache_line`, `:time`, `:result`, and `:stop`. |
| `src/mthread/core/core.cpp` | Critical | `mthread.core` implementation unit defining `extern "C" mthread_on_assert_fail()` and `#if !MTHREAD_NO_EXCEPTIONS` `error_exception` / `error_from_current_exception()`. |
| `src/mthread/time/time.cppm` | Critical | Private non-re-exported module `mthread.time`: header-free `constexpr inline` `saturating_duration()` / `saturating_deadline()` and `mthread::abi::time_abi_version()` declaration. |
| `src/mthread/time/time.cpp` | Critical | `mthread.time` implementation unit defining `time_abi_version()` for Windows `BUILD_SHARED_LIBS=ON` import libraries and GCC 15+ compatibility (no `module :private;`). |
| `src/mthread/fn/unique_fn.cppm` | Critical | Private non-re-exported module `mthread.fn`: non-virtual, RTTI-safe, move-only 48-byte SBO callable wrapper (`mthread::fn::unique_fn`) with heap fallback across `-fno-rtti` boundaries and `mthread::abi::fn_abi_version()` declaration. |
| `src/mthread/fn/unique_fn.cpp` | Critical | `mthread.fn` implementation unit defining `fn_abi_version()` for Windows `BUILD_SHARED_LIBS=ON` import libraries and GCC 15+ compatibility (no `module :private;`). |
| `src/mthread/wait/wait.cppm` | Critical | Private non-re-exported module `mthread.wait`: `make_wakeup_hook()` and overflow/24h-cap-safe `wait_until()` (imports `mthread.core`; zero cycle). |
| `src/mthread/os/os.cppm` | Critical | Private non-re-exported module `mthread.os`: `os_thread`, `set_current_thread_affinity()`, and `set_spawn_failure_countdown_for_test()` (GMF backends in `thread.cpp` and `affinity.cpp`). |
| `src/mthread/core/time.cppm` | Critical | Module partition `mthread.core:time`: defines `mthread::clock`, `duration`, `time_point`, count-up `stopwatch`, and saturating `deadline` (`remaining<Dur = duration>()`; privately imports `mthread.time`). |
| `src/mthread/exec/task.cppm` | Critical | Module partition `mthread.exec:task`: defines `task_state` (`pending`, `running`, `completed`, `cancelled`, `failed`), `is_final()`, move-only single-consume `task<T>` (`failed(error)`, `get()`, `get_in()`, `done()`, `cancel()`), `mthread::spawn()`, and module-private `task_shared*` runtime helpers. |
| `src/mthread/exec/scope.cppm` | Critical | Module partition `mthread.exec:scope`: defines non-cancelling shared handle `scoped_task<R>`, `task_scope` (`run()`, `token()`, `cancel_all()`), and `mthread::thread_scope()`. |
| `src/mthread/exec/worker_pool.cppm` | Critical | Module partition `mthread.exec:worker_pool`: defines `pool_state`, `priority`, `affinity_policy`, `pool_options` (incl. `affinity_offset`, `affinity_count`), and move-only `worker_pool` (`in_worker()`, `stop() -> result<void>`, `close() -> result<void>`). |
| `src/mthread/os/thread.cpp` | Critical | GMF-quarantined OS thread implementation (`pthread_create` on POSIX, `_beginthreadex` on Windows) supporting `errc::resource_exhausted` under `-fno-exceptions` plus atomic spawn-failure test seam. |
| `src/mthread/exec/chase_lev.hpp` | Critical | Private shared Chase-Lev work-stealing deque harness (`mthread.exec`, GenMC, LibFuzzer); keeps `fence(release)` alongside `bottom_.store(..., release)` for GenMC `v0.20.0` and TSan. |
| `src/mthread/exec/eventcount.hpp` | Critical | Private shared two-phase `eventcount` harness (`mthread.exec` and GenMC) with 3-stage spin/yield/park and `<= 24h` Android Bionic park cap. |
| `src/mthread/exec/exec.cpp` | Critical | `mthread.exec` execution engine: work-stealing `pool_shared`, `scope_state`, min-heap timer queue, priority aging (`100ms`/`250ms`), non-final `run_every` rescheduling, immutable `worker_ids` misuse detection, off-lock task disposal, and `mthread::abi::exec_abi_version()`. |
| `src/mthread/exec/exec.cppm` | Critical | Public module `export module mthread.exec;` transitively exporting `mthread.core`, `:task`, `:scope`, `:worker_pool`, and `mthread::abi::exec_abi_version()`. |
| `src/mthread/mthread.cppm.in` | Critical | Template configured into `generated/src/mthread/mthread.cppm` (`export module mthread;`) re-exporting public modules (`core`, `sync`, `exec`, optional `memory`/`diag`/`manager`) and declaring `mthread::abi::umbrella_abi_version()`. |
| `src/mthread/mthread.cpp` | Critical | Umbrella `mthread` implementation unit defining `umbrella_abi_version()` (no `module :private;`, matching sub-modules). |

### Tier 2 — Public Synchronization, Memory, Manager & Diagnostics

Core user-facing synchronization primitives, lock-free memory reclamation, optional leaf runtime manager, hardware alignment primitives, and optional `std::formatter` diagnostics.

| File | Importance | Description |
| :--- | :--- | :--- |
| `src/mthread/sync/sync.cppm` | High | Public module `export module mthread.sync;` transitively exporting `mthread.core`, `:lock`, `:rw_lock`, `:guarded`, `:limit`, `:latch`, `:barrier`, `:sharded_counter`, `:queue`, `:spsc_queue`, `:oneshot`, `:watch`, `:event`, and `mthread::abi::sync_abi_version()`. |
| `src/mthread/sync/sync.cpp` | High | `mthread.sync` implementation defining `sync_abi_version()` and opaque pimpl states (`lock_state`, `limit_state`, `event_state`, channel waiters) with `wait_until` / `stop_hook` coordination. |
| `src/mthread/sync/lock.cppm` | High | Module partition `mthread.sync:lock`: move-only non-reentrant `lock` (`hold()`, `hold(tok)`, `hold_in()`, `try_hold()`) and movable RAII `lock_guard`. |
| `src/mthread/sync/rw_lock.cppm` | High | Module partition `mthread.sync:rw_lock`: move-only writer-preferring `rw_lock` with `read_guard`/`write_guard` and owner tracking. |
| `src/mthread/sync/guarded.cppm` | High | Module partition `mthread.sync:guarded`: move-only `guarded<T>` (`with`, `with(tok, fn)`, `with_in`, `load`, `store`) with `result<U>` flattening and reference-return rejection. |
| `src/mthread/sync/limit.cppm` | High | Module partition `mthread.sync:limit`: move-only counting semaphore `limit` (`limit(n)`, `create(n)`, `hold*`, `try_hold()`) and movable RAII `limit_guard`. |
| `src/mthread/sync/latch.cppm` | High | Module partition `mthread.sync:latch`: move-only single-use `latch` (`is_ready()`, `count_down()`, `await*()`, `arrive_and_await*()`). |
| `src/mthread/sync/barrier.cppm` | High | Module partition `mthread.sync:barrier`: move-only reusable multi-phase `barrier` (`arrive_and_drop()`, `arrive_and_await*()`). |
| `src/mthread/sync/sharded_counter.cppm` | High | Module partition `mthread.sync:sharded_counter`: hardware-sized cache-aligned atomic counter (`add()`, `load()`, `take()`). |
| `src/mthread/sync/queue.cppm` | High | Module partition `mthread.sync:queue`: move-only bounded MPMC `queue<T>` (`queue(cap)`, `create(cap)`, `put*`, `get*`, `close`, `closed`, `size`, `capacity`) supporting move-only / non-default-constructible types. |
| `src/mthread/sync/spsc_queue.cppm` | High | Module partition `mthread.sync:spsc_queue`: move-only `(spsc_sender<T>, spsc_receiver<T>)` bounded lock-free channel with drain-on-close. |
| `src/mthread/sync/spsc_ring.hpp` | High | Private shared SPSC ring buffer harness compiled by `sync.cpp` and `tests/model_check/litmus_spsc.cpp`. |
| `src/mthread/sync/oneshot.cppm` | High | Module partition `mthread.sync:oneshot`: move-only `(oneshot_sender<T>, oneshot_receiver<T>)` single-value channel (completion wins over close). |
| `src/mthread/sync/oneshot_ctrl.hpp` | High | Private shared oneshot state machine harness compiled by `sync.cpp` and `tests/model_check/litmus_oneshot.cpp`. |
| `src/mthread/sync/watch.cppm` | High | Module partition `mthread.sync:watch`: move-only `(watch_sender<T>, watch_receiver<T>)` latest-value channel with explicit `seen_version`. |
| `src/mthread/sync/event.cppm` | High | Module partition `mthread.sync:event`: move-only manual-reset `event` (`set()`, `reset()`, `is_set()`, `await()`, `await_in()` returning `result<void>`) and weak-ref `notify_on_stop(tok, ev)`. |
| `src/mthread/memory/memory.cppm` | High | Optional public module `export module mthread.memory;` (`MTHREAD_ENABLE_MEMORY=ON`) exporting `mthread.core`, `:slab`, `:ebr`, `:hazard_ptr`, and `mthread::abi::memory_abi_version()`. |
| `src/mthread/memory/memory.cpp` | High | `mthread.memory` implementation defining `memory_abi_version()`. |
| `src/mthread/memory/slab.{cppm,cpp}` | High | Module partition `mthread.memory:slab`: move-only `slab_allocator` (64B–1024B classes, thread-local freelists, MPSC remote-free inbox, orphan cleanup). |
| `src/mthread/memory/ebr.{cppm,cpp}` | High | Module partition `mthread.memory:ebr`: move-only `ebr_domain` and `ebr_guard` (3-epoch reclamation, monotonic stamps, off-lock deletion). |
| `src/mthread/memory/hazard_ptr.{cppm,cpp}` | High | Module partition `mthread.memory:hazard_ptr`: move-only `hazard_domain` and `hazard_guard<T>` (Michael 2004 protocol, `seq_cst` handshake, off-lock deletion). |
| `src/mthread/coro/coro.cppm` | High | Optional public module `export module mthread.coro;` (`MTHREAD_ENABLE_CORO=ON`) exporting `mthread.core`, `:co_task`, `:async_scope`, `:sync_wait`, `:stream`, `:async_lock`, `:async_limit`, `:async_event`, `:strand`, `:combinators`, and `mthread::abi::coro_abi_version()`. |
| `src/mthread/coro/{coro,coro_timer}.cpp` | High | `mthread.coro` ABI anchor and lazy standalone timer thread for `_in()` waits (`<= 24h` Bionic cap, Win32 DLL-safe detach). |
| `src/mthread/coro/{co_task,async_scope,sync_wait,stream,async_lock,async_limit,async_event,strand,combinators}.cppm` | High | `mthread.coro` partitions: lazy symmetric-transfer `co_task<T>` + drop-safe `coro_scheduler` + `task<T>` awaiter, `async_scope` / `async_scope_ref`, `sync_wait*`, drain-on-close `stream<T>`, zero-alloc intrusive `async_lock` / `async_limit` / `async_event`, budgeted `strand`, and lazy `when_all` / `when_any` / `then` / `transfer`. |
| `src/mthread/sim/sim.cppm.in` | High | Optional public module template configured into `mthread.sim` (`MTHREAD_ENABLE_SIM=ON`), gating `:manager` via `@MTHREAD_SIM_MANAGER_EXPORTS@` and declaring `mthread::abi::sim_abi_version()`. |
| `src/mthread/sim/sim.cpp` | High | `mthread.sim` implementation defining `sim_abi_version()` and monotonic `sim_manager` owner ID generator. |
| `src/mthread/sim/{clock,faults,scheduler,manager}.cppm` | High | `mthread.sim` partitions: epoch-zero `sim_clock`, integer-ppm `fault_policy`, deterministic `sim_scheduler` + `sim_task<T>`, and optional `sim_manager` (M3–M4, requires `MTHREAD_ENABLE_MANAGER=ON`). |
| `src/mthread/manager/manager.cppm.in` | High | Optional leaf module template configured into `mthread.manager` (`MTHREAD_ENABLE_MANAGER=ON`), exporting M1–M2 partitions and gating `:coro` via `@MTHREAD_MANAGER_CORO_EXPORTS@`. |
| `src/mthread/manager/manager.cpp` | High | `mthread.manager` implementation defining `manager_abi_version()` and `next_manager_owner_id()`. |
| `src/mthread/manager/{topology,options,tracking,admission,shutdown,coro,runtime}.cppm` | High | `mthread.manager` M1–M2 & M4 partitions: core-range partitioning, options, tracked in-flight work / `coro_runs` / `scope_registry` & `wait_idle*()`, `task_class` concurrency caps (`errc::would_block`, `close_stop`), Join-Before-Stop `close()`/`stop()`/`shutdown_in()`, M4 `coro` (`run(co_task<T>)`, `strand()`, `async_scope()`), pool adoption, blocking pool, and escape hatches. |
| `src/mthread/core/cache_line.cppm` | High | Module partition `mthread.core:cache_line`: defines `cache_line_size` (128B on Apple Silicon, 64B elsewhere), aggregate `cache_aligned<T>` (`value`, `operator->`, `operator*`, `get()`), `cpu_pause()`, and `cpu_yield()`. |
| `src/mthread/core/arch.cpp` | High | Private GMF unit implementing `mthread::cpu_pause()` using architecture intrinsics (`_mm_pause`, `__builtin_ia32_pause`, ARM `yield`). |
| `src/mthread/diag/diag.cppm` | High | Optional module `export module mthread.diag;` (`MTHREAD_ENABLE_DIAG=ON`) exporting `mthread.core`, `mthread.exec`, `:stacktrace`, `:formatters`, and `mthread::abi::diag_abi_version()`. |
| `src/mthread/diag/formatters.cppm` | High | Module partition `mthread.diag:formatters`: exception-free `std::formatter` specializations for `version_info`, `time_point`, `stop_token`, `task_state`, `pool_state`, `priority`, `stack_frame`, and `stacktrace`. |
| `src/mthread/diag/diag.cpp` | High | `mthread.diag` implementation defining `MTHREAD_DIAG_API diag_abi_version()` for clean shared-library exports. |
| `include/mthread/version.hpp.in` | High | Macro-only header template configured into `generated/include/mthread/version.hpp` providing `MTHREAD_VERSION_MAJOR`, `MINOR`, `PATCH`, and `STRING`. |

### Tier 3 — CMake Toolchain Modules, Presets & Packaging

Build configuration, compiler/module enforcement, target-scoped `-fno-exceptions -fno-rtti`, sanitizers, and relocatable install metadata.

| File | Importance | Description |
| :--- | :--- | :--- |
| `CMakePresets.json` | High | Defines Ninja configure, build, and test presets: `dev`, `release`, `asan`, `tsan`, `no-except`, `fuzz`, and `bench`. |
| `cmake/StdModuleConfig.cmake` | High | Enforces Ninja generator, validates minimum Clang/GCC/MSVC versions, and checks C++23 `import std;` metadata (`CMAKE_CXX_COMPILER_IMPORT_STD` or `CMAKE_CXX_STDLIB_MODULES_JSON`). |
| `cmake/FeatureOptions.cmake` | High | Defines `MTHREAD_*` build options, probes C++23 stdlib features (`std::move_only_function`, `std::stacktrace`, `std::mdspan`), sets hidden visibility, and applies target-scoped `-fno-exceptions -fno-rtti` when `MTHREAD_NO_EXCEPTIONS=ON`. |
| `cmake/Sanitizers.cmake` | Medium | Configures `MTHREAD_SANITIZER` (`None`, `ASanUBSan`, `TSan`, `MSan`, `LibFuzzer`), runs compile/link probes, sets Android `ASAN_OPTIONS=detect_leaks=0`, and implements `mthread_apply_sanitizers()`. |
| `cmake/CompilerWarnings.cmake` | Medium | Implements `mthread_apply_warnings(target [NO_WERROR])` (`-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion -Wshadow -Wnon-virtual-dtor` / `/W4 /permissive- /wd4251 /wd4275 /wd4324`). |
| `cmake/PlatformBackends.cmake` | Medium | Probes host availability of `sys/epoll.h`, `liburing`, `libnuma`, `sys/event.h` (`kqueue`), and `winsock2.h` (`IOCP`) for future I/O and affinity backends. |
| `cmake/UpdateCompileCommands.cmake` | Medium | Build-time script invoked by `mthread_compile_commands_symlink` (`PROJECT_IS_TOP_LEVEL AND MTHREAD_UPDATE_COMPILE_COMMANDS`; `ON` only in `dev` preset) to update `build/compile_commands.json`. |
| `cmake/MthreadConfig.cmake.in` | Medium | CMake package config template that includes `MthreadTargets.cmake` for downstream `find_package(Mthread CONFIG REQUIRED)` consumers. |

### Tier 4 — Verification Suites, Hygiene Audits & CI Pipelines

Automated correctness, layout, exception-free parity, negative compile-fail, static hygiene, and CI matrix coverage.

| File | Importance | Description |
| :--- | :--- | :--- |
| `tests/CMakeLists.txt` | High | Discovers `mtest` (`find_package` + pinned `FetchContent` fallback), wires all `mtest` executables, defines target-scoped `mthread_test_no_except_parity`, propagates `MTHREAD_TEST_ENV`, and includes `compile_fail/`. |
| `tests/unit/test_layout.cpp` | High | Enforces compile-time and runtime layout contracts (`error` 1B size/align/lock-free, `deadline` / `stopwatch` sizes, `unique_fn <= cache_line_size`, `cache_aligned<T>` padding and `offsetof` checks). |
| `tests/unit/test_no_except_parity.cpp` | High | Pure-Mthread executable built with `-fno-exceptions -fno-rtti` and `-Werror` verifying full API parity (`error`, `result`, `deadline`, `stopwatch`, `MTHREAD_CO_TRY`, `stop_source`, `link`, `on_request_weak`, `spawn`, `thread_scope`, `worker_pool`, `lock`, `guarded`, `limit`, `latch`, `barrier`, `sharded_counter`, `queue`, `event`, `notify_on_stop`, formatters) and zero-allocation core fast paths via overridden `operator new`. |
| `tests/unit/test_core.cpp` | High | Unit suite covering `error`/`errc`/`result`, `stopwatch`, `deadline::remaining<Dur>()`, coroutine `MTHREAD_CO_TRY` macros, `error_exception`, inline/heap `unique_fn`, `cache_aligned<T>` accessors, `stop_source::link`, `stop_token::on_request_weak`, `stop_hook` edge cases, stop-vs-wait stress, and formatters. |
| `tests/unit/test_sync.cpp` | High | Unit suite covering `lock` (`hold*`, `try_hold`, re-entry `misuse`), `rw_lock`, `guarded<T>`, `limit` (`create`, `try_hold`), `latch` (`is_ready()`), `barrier`, `sharded_counter`, `queue<T>`, `event`, and `notify_on_stop`. |
| `tests/unit/test_exec.cpp` | High | Unit suite covering `mthread::spawn`, `task<T>` single-consume `get*`, immediate pending drop cancel, `worker_pool` (`create`, `post`, `scope`, timers, aging, `in_worker()`, `stop() -> result<void>`, `~worker_pool()` from own worker), spawn-failure test seam, and `mthread::thread_scope`. |
| `tests/unit/test_memory.cpp` | High | Unit suite covering `slab_allocator` (incl. MPSC remote-free, orphan cleanup), `ebr_domain`/`ebr_guard`, and `hazard_domain`/`hazard_guard<T>` (incl. delayed reclamation and ABA stress). |
| `tests/unit/test_coro.cpp` | High | Unit suite covering `mthread.coro` (`co_task<T>`, 100k-deep symmetric-transfer chain, `async_scope`, `sync_wait*`, `stream<T>`, `async_lock`/`async_limit`/`async_event`, `strand`, combinators). |
| `tests/unit/test_coro_alloc.cpp` | High | Zero-heap-allocation verification for contended non-timed coroutine handoffs and composed pipelines via overridden `operator new`. |
| `tests/unit/test_sim.cpp` | High | Unit suite covering `sim_clock`, `fault_policy`, `sim_scheduler` deterministic replay, and `sim_task<T>`. |
| `tests/unit/test_sim_manager_parity.cpp` | High | By-hand parity and determinism suite for `sim_manager` (M3–M4) over `sim_scheduler`. |
| `tests/unit/test_manager.cpp` | High | Unit suite covering `mthread.manager` M1–M2 & M4 lifecycle, pool adoption, `wait_idle*()`, `stop()`/`shutdown_in()`, blocking pool, core partitioning, `task_class` admission/misuse, and coroutine scopes. |
| `tests/unit/test_manager_parity.cpp` | High | Pure-Mthread `-fno-exceptions -fno-rtti` parity suite for `mthread.manager` M1–M2 & M4. |
| `tests/unit/test_manager_shared_scenarios.cpp` | High | Shared manager test scenarios run across both `mthread::manager` and `sim_manager`. |
| `tests/sim/{CMakeLists.txt,test_sim_sweep.cpp,test_coro_fairness.cpp}` | High | Deterministic 10,000-seed cancellation/fault/manager-shutdown sweep and coroutine/strand/scope fairness suite. |
| `specs/{chase_lev_deque,eventcount,async_scope_teardown}.tla` | High | TLA+ model-checking specs verified by TLC via `scripts/RunModelCheck.py`. |
| `tests/model_check/litmus_{chase_lev,eventcount,eventcount_multi,spsc,oneshot}.cpp` | High | Shared-header weak-memory litmus tests run in CTest and GenMC `v0.20.0` via `scripts/RunModelCheck.py`. |
| `tests/unit/test_death.cpp` | High | Pure-Mthread death test harness (driven by `tests/unit/run_death_test.cmake`) verifying always-on `MTHREAD_REQUIRE` terminations in all build modes (`lock::hold()`, `guarded::with()`, `limit(0)`, `queue(0)`, moved-from handles). |
| `tests/unit/test_update_example.cpp` | High | Standalone test compiling and verifying the complete Section 5 example from `plan/archive/v0.1.1-api-update.md`. |
| `tests/unit/test_bootstrap.cpp` | Medium | Smoke test validating `library_version()` against `VERSION` macros, `umbrella_abi_version()`, `MTHREAD_ASSERT`, and `import std;` integration. |
| `tests/compile_fail/CMakeLists.txt` | Medium | Registers negative compile-fail CTest targets ensuring misused APIs fail to build with expected compiler diagnostics. |
| `tests/compile_fail/compile_fail_cases.cpp` | Medium | Negative compile-fail cases (`ignored_*`, `bare_int_error`, `copy_*` move-only handles/guards, `throwing_stop_callback`, unitless durations, `mixed_clock_run_at`, `ref_return_*`, `post_non_void`, `bad_format*`, `throw_in_noexcept`). |
| `tests/compile_fail/run_compile_fail.cmake` | Medium | CTest driver invoking `cmake --build` on a compile-fail target and asserting non-zero exit status plus matching regex diagnostics. |
| `scripts/CheckCacheLines.py` | High | Static audit enforcing `cache_line_size` definitions, `test_layout.cpp` assertions, `.cppm` purity (no `import std.compat;`, anonymous namespaces, or unauthorized `#include`s), and multi-atomic cache alignment. |
| `scripts/Verify.py` | High | Unified build/test/install/example runner (`--quick`, `--full`, `--status`, opt-in `--tsan` with Android/Bionic auto-skip, OS lock guard, compact summary table, logs under `build/.verify-logs/`). |
| `scripts/RunTidy.py` | High | Parallel `clang-tidy` runner with auto-discovery (excludes `compile_fail/`, `install_consumer/`, and `.cppm`), `build/{dev,no-except,bench,fuzz}` routing, BMI presence check, RAM-aware `-j`, noise filtering, `--warnings-as-errors='*'`, and `--changed`. |
| `scripts/CheckHygiene.py` | Medium | Read-only-by-default UTF-8/BOM, LF, final-newline, trailing-whitespace, and chunked `clang-format` checker/fixer (`--check`, `--fix`, `--dry-run`, `--skip-clang-format`). |
| `scripts/CheckVersionSync.py` | Medium | Read-only validator checking canonical `VERSION` against `AGENTS.md`, `README.md`, `CHANGELOG.md`, `plan/README.md`, and `plan/roadmap.md` (`*(Current)*` marker and API-compat target). |
| `scripts/check_manager_imports.py` | High | Static boundary audit enforcing public-module-only imports, header allowlist, zero internal namespaces, and zero `virtual` inside `mthread.manager`. |
| `.github/actions/setup-toolchain/action.yml` | Medium | Composite action installing SHA-256-verified pinned CMake `4.5.2` and Ninja `1.13.2` across Linux, macOS, and Windows. |
| `.github/workflows/ci-matrix.yml` | Medium | GitHub Actions matrix (`actions/checkout@v6` for SHA-256 repo): Ubuntu Clang 21 (`Debug`, `Release Shared`), Ubuntu GCC 16 (`Release`), macOS Homebrew LLVM (`Debug`, `Release Shared`), Windows MSVC (`Debug`, `Release Shared`), cross-OS `tests/install_consumer/`, and parallel `clang-tidy` (`scripts/RunTidy.py`, `fuzz` on `libstdc++-15`). |
| `.github/workflows/ci-sanitizers.yml` | Medium | GitHub Actions workflow (`actions/checkout@v6`) running `asan` (ASan+UBSan+LSan), `tsan` (with `llvm-symbolizer-21`), `no-except` on Ubuntu Clang 21 + `libc++-21`, and bounded `fuzz-smoke` on Clang 21 + `libstdc++-15`. |
| `.github/workflows/ci-layout-audit.yml` | Medium | GitHub Actions workflow (`actions/checkout@v6`) running fast PR-blocking `hygiene-and-sync` (`clang-format-21` + `CheckHygiene.py` + `CheckVersionSync.py`), `scripts/CheckCacheLines.py`, `scripts/check_manager_imports.py`, and `mthread_test_layout` (Clang 21). |
| `.github/workflows/ci-model-check.yml` | Medium | GitHub Actions workflow (`actions/checkout@v6`, `actions/cache@v5`) running TLC (`specs/*.tla`) and GenMC `v0.20.0` (`-std=c++23`, `Release`, cached install prefix, `timeout-minutes: 10`, `<pthread.h>` under `MTHREAD_GENMC_SINGLE_SHOT`) via `scripts/RunModelCheck.py`. |
| `tsan.supp` | Low | ThreadSanitizer suppression file placeholder scoped for verified OS/driver false positives (`TSAN_OPTIONS`). |

### Tier 5 — Buildable Examples

Self-contained C++23 module (`import std; import mthread;`) programs compiled with `-Werror` across all presets when `MTHREAD_BUILD_EXAMPLES=ON`.

| File | Importance | Description |
| :--- | :--- | :--- |
| `examples/CMakeLists.txt` | Medium | Configures all eight example executables with `mthread::mthread`, feature options/gates, strict warnings, and active sanitizers. |
| `examples/README.md` | Medium | Index table mapping `examples/01`–`08` to targets, feature flags, demonstrated APIs, and run commands. |
| `examples/01_tasks_and_cancellation.cpp` | Medium | Demonstrates `mthread::spawn()`, cooperative `stop_token::sleep()`/`.check()`, `get_in()`, move-only payloads, `stop_source`/`stop_hook`, `link()`, `on_request_weak()`, and `task::cancel()`. |
| `examples/02_worker_pool.cpp` | Medium | Demonstrates `mthread::worker_pool::create()`, priority tasks, `post()`, `run_after()`, `run_at()`, `run_every()`, `in_worker()`, `scope()`, `close()` misuse detection, and `stop()`. |
| `examples/03_sync_primitives.cpp` | Medium | Demonstrates `lock`, `guarded<T>`, `limit::create()`, `event` + `notify_on_stop()`, `rw_lock`, `latch`, `barrier`, and `sharded_counter`. |
| `examples/04_producer_consumer_queue.cpp` | Medium | Demonstrates a `mthread::thread_scope` producer/consumer pipeline over bounded `queue<job_item>::create()` with shared `deadline`, `guarded<int>`, move-only payloads, and `close()` draining. |
| `examples/05_manager_and_channels.cpp` | Medium | Demonstrates split channels (`spsc_queue`, `oneshot`, `watch`) and `mthread.manager` M1–M2 (`task_class`, caller `stop_token`, `run_blocking()`, `wait_idle()`, `shutdown_in()`, by-hand parity). |
| `examples/06_deterministic_sim.cpp` | Medium | Demonstrates `mthread.sim` (`sim_clock`, `fault_policy`, `sim_scheduler` replay, `sim_manager` M3–M4 incl. `async_scope` teardown). |
| `examples/07_coroutines_and_scopes.cpp` | Medium | Demonstrates `mthread.coro` (`co_task<T>`, `stream<T>`, `async_lock`, `async_limit`, `async_event`, `strand`, `transfer`, `when_all`/`when_any`, `then`, `co_await task<T>`) and `mthread.manager:coro` (M4) with by-hand parity. |
| `examples/08_memory_reclamation.cpp` | Medium | Demonstrates `mthread.memory` (`slab_allocator` remote free, `ebr_domain` 3-epoch reclamation, and `hazard_domain` protection). |

### Tier 6 — Planning, Governance, Formatting & Repo Hygiene

Authoritative roadmap/architecture specs, contributor docs, licensing, and tooling configuration files.

| File | Importance | Description |
| :--- | :--- | :--- |
| `AGENTS.md` | High | Primary AI-agent and contributor engineering guide, command reference, ranked file inventory, and architectural invariants. |
| `plan/README.md` | Medium | Plan index, Mermaid dependency-ordered timeline (`v0.1.1`–`v1.0.0`), milestone tracker, and promotion gate summary. |
| `plan/roadmap.md` | Medium | Single source of truth for versioning policy, API conventions, proposed public APIs, `errc`/CMake plans, design decisions, milestones, exit gates, and promotion gates (`v0.0.1`–`v1.0.0`). |
| `plan/architecture.md` | Medium | Full implemented-and-planned repository tree, design rationale table, and module/pimpl/lock-ordering invariants. |
| `plan/implementation-guide.md` | Medium | CMake 4.5+ module rules, `Mtest` / `-fno-exceptions` / cross-RTTI rules, local Android Clang probe findings, wiring rules, and verification commands. |
| `plan/archive/v0.1.1-api-update.md` | Low | Archived historical API update design spec implemented in `v0.1.1`. |
| `plan/archive/v0.2.0-release-summary.md` | Low | Archived `v0.2.0` release summary, module refactor record, and deferred `v0.3.0` API-ergonomics items. |
| `README.md` | Medium | User-facing project overview, implemented module catalog, requirements, quick example, and build/run instructions. |
| `CONTRIBUTING.md` | Medium | Contributor guidelines covering `import std;`, GMF quarantine, explicit `inline`, RTTI safety, formatting, and `clang-tidy`. |
| `CHANGELOG.md` | Medium | Keep-a-Changelog release history; authoritative record of released changes. Read the file itself for the versions it covers. |
| `SECURITY.md` | Low | Private vulnerability reporting instructions and expected triage timeline. |
| `LICENSE` | Low | Apache License v2.0 with LLVM Exceptions text governing repository distribution. |
| `.clang-format` | Low | LLVM-based C++23 formatting configuration (4-space indent, 100-column limit, `Attach` braces, left pointer alignment). |
| `.clang-tidy` | Low | Static analysis check configuration (`bugprone-*`, `concurrency-*`, `performance-*`, `modernize-*`, `bugprone-unused-return-value.AllowCastToVoid: 'true'`, scoped to `(src|include)/mthread/.*`). |
| `.editorconfig` | Low | Enforces UTF-8, LF line endings, final newlines, trailing-whitespace trimming, and per-language indentation rules. |
| `.gitattributes` | Low | Enforces consistent LF normalization across scripts, CMake, C++, YAML, JSON, and Markdown files. |
| `.gitignore` | Low | Excludes `build/`, `_deps/`, `.cache/`, `compile_commands.json`, BMI artifacts (`*.pcm`, `*.bmi`, `*.gcm`, `*.ifc`), Python cache (`__pycache__/`, `*.py[cod]`), and IDE/OS temp files. |
| `.github/CODEOWNERS` | Low | Default code owner assignment (`* @Dharmik-afk`). |

### Module Dependency Topology (Implemented & Planned)

```text
[Implemented]
  mthread.core (mthread::core)
   ├── mthread.sync (mthread::sync)
   ├── mthread.exec (mthread::exec)
   ├── mthread.memory (mthread::memory, optional)
   ├── mthread.coro (mthread::coro, optional)
   ├── mthread.sim (mthread::sim, optional; includes :manager M3-M4 when MTHREAD_ENABLE_MANAGER=ON)
   ├── mthread.diag (mthread::diag, optional)
   └── mthread.manager (mthread::manager, optional leaf; M1-M2, M4; imports public modules only)
        └── re-exported by umbrella `mthread` (mthread::mthread)

[Planned Sub-Modules & Extensions (see plan/architecture.md & plan/roadmap.md)]
  mthread.core
   ├── mthread.diag      (extensions: deadlock & metrics v0.8.0)
   ├── mthread.io        (v0.6.0)
   ├── mthread.sim.io    (v0.6.0, built when MTHREAD_ENABLE_IO=ON)
   ├── mthread.par       (v0.7.0)
   └── mthread.manager   (extensions: M5 io v0.6.0, M6 par v0.7.0, M7 diag v0.8.0)
```

---

## Architectural & Coding Invariants

Do **not** break these rules when adding or modifying code:

1. **Strict `import std;` & `.cppm` Purity:**
   - Every `.cppm` and `.cpp` translation unit uses `import std;` exclusively. Never use `import std.compat;` or `#include` standard C/C++ headers in `.cppm` files.
   - Never place anonymous namespaces (`namespace { ... }`) in `.cppm` module interfaces; use unexported module-linkage helpers or `.cpp` implementation units to prevent subobject-linkage and ODR errors.
   - Every public sub-module above `mthread.core` must `export import mthread.core;` (`mthread.core` exports `result<T>`, `error`, `deadline`, `stopwatch`, `stop_token`, `MTHREAD_ASSERT`, `MTHREAD_REQUIRE`).
   - **Explicit `inline` in `.cppm`:** In C++20/23 module interfaces, member functions defined inside a class body are **not** implicitly `inline`. Non-template, non-`constexpr` methods defined in-class inside `.cppm` must carry explicit `inline`.
2. **Global Module Fragment (GMF) Quarantine:**
   - `include/mthread/macros.hpp` and `include/mthread/version.hpp.in` must remain **macro-only** with zero standard library or OS `#include`s (and keep `// NOLINTBEGIN(modernize-macro-to-enum)` around `MTHREAD_VERSION_*` `#define`s).
   - Public `.cppm` interfaces may `#include <mthread/macros.hpp>` inside `module;` solely for preprocessor macros (`MTHREAD_*_API`, `MTHREAD_ASSERT`, `MTHREAD_REQUIRE`, `MTHREAD_CO_TRY`, `MTHREAD_CO_TRY_VOID`, `MTHREAD_VERSION_*`).
   - OS/platform headers (`<liburing.h>`, `<sys/epoll.h>`, `<sys/event.h>`, `<winsock2.h>`, `<pthread.h>`, `<sched.h>`, `<numa.h>`, `<intrin.h>`) belong strictly inside the GMF (`module;`) of `PRIVATE` `.cpp` implementation units.
3. **CMake 4.5+, Visibility & Shared-Library Discipline:**
   - Guard global CMake state (`CMAKE_CXX_STANDARD`, `CMAKE_CXX_STANDARD_REQUIRED`, `CMAKE_CXX_EXTENSIONS`, `CMAKE_CXX_SCAN_FOR_MODULES`, `CMAKE_EXPORT_COMPILE_COMMANDS`, `include(CTest)`) inside `if(PROJECT_IS_TOP_LEVEL)`.
   - Never use `CXX_MODULE_STD`; CMake 4.5 activates `import std;` from `cxx_std_23` + `CXX_SCAN_FOR_MODULES ON`.
   - Configure every sub-module target via `mthread_configure_submodule(target_name export_name macro_prefix)`. Never hardcode `STATIC` or `SHARED`; annotate exported symbols with the target's `MTHREAD_<MOD>_API` macro (`macros.hpp` keeps active-target macros only; add future ones when their targets land).
   - Include generated output roots (`${MTHREAD_GENERATED_INCLUDE_DIR}`, `${MTHREAD_GENERATED_SRC_DIR}`) in `FILE_SET` `BASE_DIRS` for CMake 4.5 and `install(EXPORT ...)` compatibility.
   - Keep an exported ABI symbol in every module implementation `.cpp` unit (`time_abi_version()`, `fn_abi_version()`, `sync_abi_version()`, `exec_abi_version()`, `memory_abi_version()`, `coro_abi_version()`, `sim_abi_version()`, `diag_abi_version()`, `manager_abi_version()`, `umbrella_abi_version()`) so Windows `BUILD_SHARED_LIBS=ON` builds generate valid import libraries without `module :private;` (which GCC 15 rejects).
   - Never hardcode Mthread's version literal outside `VERSION`.
4. **Exception-Free Parity, RTTI Boundary & Test Hygiene:**
   - Keep `MTHREAD_NO_EXCEPTIONS` (`-fno-exceptions -fno-rtti` / `/EHs-c- /GR-`) target-scoped (`PRIVATE` on `mthread_*`, `mthread_test_no_except_parity`, and `tests/compile_fail/`), never global, so `mtest` stays unaffected.
   - Keep shared/type-erased abstractions (`unique_fn`, `task_shared_base`, opaque pimpl states) free of `virtual` + `typeinfo` so `-fno-rtti` libraries link cleanly with RTTI-enabled consumers/tests.
   - Only pass `NO_WERROR` to `mthread_apply_warnings(...)` on test executables importing external `mtest` modules; library targets and pure-Mthread parity tests keep `-Werror` active when `MTHREAD_WERROR=ON`.
   - Keep runtime library failures exception-free (`mthread::error` / `result<T>`) and extend `tests/unit/test_no_except_parity.cpp` alongside new public APIs.
   - Call `mthread_apply_sanitizers(...)` on new test targets and propagate `MTHREAD_TEST_ENV` to CTest properties so Android Bionic runs with `ASAN_OPTIONS=detect_leaks=0`.
   - **CI note:** The GitHub repository uses **native SHA-256 object IDs** (`extensions.objectformat=sha256`), so all workflows must use `actions/checkout@v6` (or newer). External `Mtest` currently runs on Ubuntu Clang 21 (`dev`, `release-shared`, `asan`, `tsan`, `no-except`); macOS (`sa_handler` macro), Windows (POSIX-only), and GCC 16 (`mtest-platform_posix.cpp:159` ICE) pass `-DMTHREAD_BUILD_TESTS=OFF` in CI until `Mtest` is updated.
5. **Naming & Formatting Conventions:**
   - C++ identifiers: `small_snake_case` for namespaces (`mthread::fn`, `mthread::abi`), types (`version_info`), functions (`library_version()`, `mthread_on_assert_fail()`), and variables; `UPPER_SNAKE_CASE` for `MTHREAD_*` macros and CMake options/definitions.
   - Formatting: follow [.clang-format](.clang-format) (LLVM base, 4-space indent, 100-column limit, `Attach` braces, left pointer/reference alignment), [.editorconfig](.editorconfig) (4-space indent for C++/Python/`CMakeLists.txt`; 2-space indent for `.cmake`, `.yml`, `.yaml`, `.json`, `.md`; UTF-8; LF; final newline; no trailing whitespace), and [.gitattributes](.gitattributes) (LF line endings).

---

## Version Bump Checklist

Whenever bumping the project version (patch, minor, or major), complete every tick box below in the same release commit so no doc or roadmap reference goes stale:

- [ ] Bump [VERSION](VERSION) (`MAJOR.MINOR.PATCH` only; never hardcode the version literal in CMake or C++).
- [ ] Update `AGENTS.md`: **Current Status**, **Current State vs. Planned Roadmap** banner, and the `VERSION` row in the Repository Source Inventory.
- [ ] Update [README.md](README.md): current version line (and API overview/examples if changed).
- [ ] Update [CHANGELOG.md](CHANGELOG.md): add `## [X.Y.Z] - YYYY-MM-DD` (include a short `### Upgrading from <prev>` note whenever a pre-1.0 release breaks the public API).
- [ ] Update [plan/README.md](plan/README.md): Milestone Tracker status and git ref.
- [ ] Update [plan/roadmap.md](plan/roadmap.md): move `*(Current)*` to the new milestone (pre-1.0: `0.MINOR.0` for cohesive feature waves — may break with an `### Upgrading from <prev>` note; `0.MINOR.PATCH` strictly for bugfixes/docs/non-breaking updates; use git prerelease tags for multi-stage checkpoints).
- [ ] Run `python3 scripts/CheckVersionSync.py`, `python3 scripts/CheckHygiene.py`, `python3 scripts/CheckCacheLines.py`, `python3 scripts/Verify.py --full` (reconfigures/builds/tests `dev` — validating `VERSION` vs `MTHREAD_VERSION_*` and `library_version()` — plus `release`, `asan`, `no-except`, `release-shared`, `no-diag`, install, and examples), and `python3 scripts/RunTidy.py`.
- [ ] Commit and tag the release (`git tag vX.Y.Z`), and verify `git remote -v` if pushing the tag.

---

## Promotion Gates & Agent Verification Checklist

From `v0.1.0` onward, [plan/roadmap.md](plan/roadmap.md) tracks progressive verification gates before tagging: **Module Hygiene**, **Memory & Thread Safety**, **Weak-Memory Correctness** (from `v0.2.0` lock-free deques), **Exception-Free Parity**, **Cache-Line Discipline**, and **Deterministic Replay** (from `v0.4.0` `mthread.sim`).

Before finishing any change:
1. Run `python3 scripts/CheckHygiene.py` (checks UTF-8/BOM, LF, final newline, trailing whitespace, and `clang-format` across tracked files).
2. Build module BMIs (`python3 scripts/Verify.py --quick`) and run `python3 scripts/RunTidy.py --changed` (or full `python3 scripts/RunTidy.py` for broader changes).
3. For CMake, module-interface, macro, or runtime/concurrency changes, run `python3 scripts/Verify.py --full` (and `python3 scripts/CheckCacheLines.py`).
4. When touching version numbers or release docs, run `python3 scripts/CheckVersionSync.py`.
5. Synchronize [README.md](README.md), [CHANGELOG.md](CHANGELOG.md), [plan/](plan/README.md), and `AGENTS.md` whenever modules, targets, options, or commands change.
6. Do not judge a file's contents from its description in this inventory. Open the file before reporting what it contains or lacks; if it is unavailable, say it is unverified.
