# Mthread Modules-First Architecture Blueprint

## 1. Repository Layout (Implemented & Planned)

```text
Mthread/
├── .github/
│   ├── CODEOWNERS
│   ├── actions/
│   │   └── setup-toolchain/action.yml     # Pinned SHA-256-verified CMake 4.5.2 & Ninja 1.13.2
│   └── workflows/
│       ├── ci-matrix.yml                  # Linux/macOS/Windows, shared install-consumer & parallel RunTidy.py job
│       ├── ci-sanitizers.yml              # TSan, ASan+UBSan+LSan, -fno-exceptions & LibFuzzer smoke job
│       ├── ci-layout-audit.yml            # Fast hygiene-and-sync (clang-format-21) + test_layout & CheckCacheLines.py
│       ├── ci-model-check.yml             # GenMC weak-memory runs (-std=c++23) + TLC via scripts/RunModelCheck.py
│       ├── [Planned] ci-stress-nightly.yml
│       └── [Planned] release.yml
├── .clang-format
├── .clang-tidy
├── .editorconfig
├── .gitattributes
├── .gitignore
├── VERSION                                # Single SemVer source of truth (CMAKE_CONFIGURE_DEPENDS)
├── CMakeLists.txt                         # CMake 4.5+, C++23, FILE_SET CXX_MODULES, modular targets
├── CMakePresets.json                      # Ninja-only presets: dev, release, tsan, asan, no-except, fuzz, bench
├── CONTRIBUTING.md
├── SECURITY.md
├── LICENSE
├── README.md
├── CHANGELOG.md
├── tsan.supp
│
├── cmake/
│   ├── CompilerWarnings.cmake
│   ├── Sanitizers.cmake
│   ├── StdModuleConfig.cmake
│   ├── PlatformBackends.cmake
│   ├── FeatureOptions.cmake
│   ├── UpdateCompileCommands.cmake
│   └── MthreadConfig.cmake.in
│
├── include/                               # ONLY preprocessor macros (modules cannot export macros)
│   └── mthread/
│       ├── macros.hpp                     # Active-target MTHREAD_*_API macros only, MTHREAD_ASSERT, MTHREAD_CO_TRY[_VOID]
│       └── version.hpp.in                 # Configured MTHREAD_VERSION_* macros (zero standard headers)
│
├── plan/
│   ├── README.md                          # Index, dependency-ordered timeline & tracker
│   ├── roadmap.md                         # Versioning policy, conventions, milestones, APIs & gates
│   ├── architecture.md                    # Repo tree, rationale & runtime invariants
│   ├── implementation-guide.md            # CMake 4.5+, toolchain, testing & verification rules
│   └── archive/
│       ├── v0.1.1-api-update.md           # Historical API spec implemented in v0.1.1
│       └── v0.2.0-release-summary.md      # Historical release summary & deferred v0.3.0 items
│
├── src/
│   └── mthread/
│       ├── mthread.cppm.in                # Umbrella module interface template (declares umbrella_abi_version)
│       ├── mthread.cpp                    # Umbrella ABI anchor (no module :private;, matches sub-modules)
│       │
│       ├── time/                          # Private non-re-exported module mthread.time
│       │   ├── time.cppm                  # saturating_duration, saturating_deadline, time_abi_version decl
│       │   └── time.cpp                   # time_abi_version() ABI anchor
│       ├── fn/                            # Private non-re-exported module mthread.fn
│       │   ├── unique_fn.cppm             # RTTI-safe move-only 48B SBO unique_fn, fn_abi_version decl
│       │   └── unique_fn.cpp              # fn_abi_version() ABI anchor
│       ├── wait/                          # Private non-re-exported module mthread.wait
│       │   ├── wait.cppm                  # make_wakeup_hook, wait_until (imports mthread.core)
│       │   └── wait.cpp
│       ├── os/                            # Private non-re-exported module mthread.os
│       │   ├── os.cppm                    # os_thread, set_current_thread_affinity, test seam
│       │   ├── thread.cpp                 # GMF pthread_create / _beginthreadex wrapper
│       │   └── affinity.cpp               # GMF sched_setaffinity / pthread_setaffinity_np / SetThreadGroupAffinity
│       │
│       ├── core/                          # mthread.core (public vocabulary; zero public internal deps)
│       │   ├── core.cppm                  # export module mthread.core;
│       │   ├── core.cpp                   # extern "C" mthread_on_assert_fail() & optional error_exception helpers
│       │   ├── cache_line.cppm            # mthread.core:cache_line (cache_aligned<T>, cpu_pause/yield)
│       │   ├── arch.cpp                   # GMF intrinsics (x86 _mm_pause, ARM yield)
│       │   ├── time.cppm                  # mthread.core:time (clock, duration, time_point, stopwatch, deadline)
│       │   ├── result.cppm                # mthread.core:result (1-byte error/errc, result<T>, ok/fail, formatters)
│       │   ├── stop.cppm                  # mthread.core:stop (stop_source, stop_token, stop_hook)
│       │   ├── stop.cpp                   # Pimpl stop_state state machine
│       │   └── [Planned v0.6.0]           # lock_order.hpp (debug-only lock-hierarchy assertions)
│       │
│       ├── sync/                          # mthread.sync (blocking synchronization & bounded channels)
│       │   ├── sync.cppm                  # export module mthread.sync;
│       │   ├── sync.cpp                   # sync_abi_version() + pimpl lock/rw_lock/limit/latch/barrier/sharded_counter/event state
│       │   ├── lock.cppm                  # mthread.sync:lock (move-only lock, lock_guard)
│       │   ├── rw_lock.cppm               # mthread.sync:rw_lock (writer-preferring rw_lock, read_guard, write_guard)
│       │   ├── guarded.cppm               # mthread.sync:guarded (move-only guarded<T>)
│       │   ├── limit.cppm                 # mthread.sync:limit (move-only limit, limit_guard)
│       │   ├── latch.cppm                 # mthread.sync:latch (move-only single-use latch)
│       │   ├── barrier.cppm               # mthread.sync:barrier (move-only reusable barrier)
│       │   ├── sharded_counter.cppm       # mthread.sync:sharded_counter (hardware-sized cache-aligned counter + take())
│       │   ├── queue.cppm                 # mthread.sync:queue (move-only bounded queue<T>, sole MPMC name)
│       │   ├── spsc_queue.cppm            # mthread.sync:spsc_queue (move-only split spsc_sender/spsc_receiver)
│       │   ├── spsc_ring.hpp              # Private shared SPSC ring harness (mthread.sync + GenMC)
│       │   ├── oneshot.cppm               # mthread.sync:oneshot (move-only split oneshot_sender/oneshot_receiver)
│       │   ├── oneshot_ctrl.hpp           # Private shared oneshot state machine harness (mthread.sync + GenMC)
│       │   ├── watch.cppm                 # mthread.sync:watch (split watch_sender/watch_receiver, seen_version)
│       │   ├── event.cppm                 # mthread.sync:event (move-only manual-reset event)
│       │   └── [Planned]                  # v0.8.0: lock_all
│       │
│       ├── exec/                          # mthread.exec (tasks, scopes & worker pools)
│       │   ├── exec.cppm                  # export module mthread.exec;
│       │   ├── chase_lev.hpp              # Private shared Chase-Lev deque harness (mthread.exec + GenMC + fuzz)
│       │   ├── eventcount.hpp             # Private shared two-phase eventcount harness (mthread.exec + GenMC)
│       │   ├── exec.cpp                   # [Planned v0.6.0 split: exec, task_state, schedule_state, scope_state, pool_internal.hpp, pool_scheduler, pool_timer, pool_worker, pool_lifecycle, exec_cache_line.hpp]
│       │   ├── [Planned v0.6.0]           # schedule_handle.cppm (dedicated repeating-schedule handle separated from task<T>)
│       │   ├── task.cppm                  # mthread.exec:task (move-only task<T>, task_state, spawn, failed)
│       │   ├── scope.cppm                 # mthread.exec:scope (task_scope, scoped_task<R>, thread_scope)
│       │   └── worker_pool.cppm           # mthread.exec:worker_pool (move-only worker_pool, pool_state, priority, options)
│       │
│       ├── memory/                        # mthread.memory (optional public, MTHREAD_ENABLE_MEMORY=ON)
│       │   ├── memory.cppm                # export module mthread.memory;
│       │   ├── memory.cpp                 # memory_abi_version()
│       │   ├── slab.cppm                  # mthread.memory:slab (move-only slab_allocator, 64B-1024B classes)
│       │   ├── slab.cpp                   # Thread-local freelists, MPSC remote-free inbox, orphan cleanup
│       │   ├── ebr.cppm                   # mthread.memory:ebr (move-only ebr_domain, ebr_guard)
│       │   ├── ebr.cpp                    # 3-epoch reclamation, monotonic stamps, off-lock deletion
│       │   ├── hazard_ptr.cppm            # mthread.memory:hazard_ptr (move-only hazard_domain, hazard_guard<T>)
│       │   ├── hazard_ptr.cpp             # Michael (2004) hazard pointers, seq_cst handshake, off-lock deletion
│       │   └── [Planned v0.6.0]           # retire_list.hpp, tls_domain_cache.hpp (private shared helpers)
│       │
│       ├── sim/                           # mthread.sim (optional deterministic sim, MTHREAD_ENABLE_SIM=ON)
│       │   ├── sim.cppm.in                # Umbrella-style template gating :manager via @MTHREAD_SIM_MANAGER_EXPORTS@
│       │   ├── sim.cpp                    # sim_abi_version() & monotonic sim_manager owner id generator
│       │   ├── clock.cppm                 # mthread.sim:clock (sim_clock anchored at epoch zero)
│       │   ├── faults.cppm                # mthread.sim:faults (fault_policy, integer ppm rates, validation)
│       │   ├── scheduler.cppm             # mthread.sim:scheduler [Planned v0.6.0 split: sim_rng.hpp, sim_task.cppm, sim_scheduler.{cppm,cpp}]
│       │   └── manager.cppm               # mthread.sim:manager (M3 sim_manager; [Planned v0.6.0: thin sim_backend.cppm adapter over private basic_manager.hpp + public-only Manual-Equivalence])
│       │
│       ├── diag/                          # mthread.diag (optional diagnostics & formatters)
│       │   ├── diag.cppm                  # export module mthread.diag;
│       │   ├── diag.cpp                   # diag_abi_version()
│       │   ├── stacktrace.cppm            # mthread.diag:stacktrace (is_supported, capture_addresses, capture)
│       │   ├── stacktrace.cpp             # GMF std::stacktrace / _Unwind_Backtrace+dladdr+demangle / CaptureStackBackTrace / stub
│       │   ├── formatters.cppm            # mthread.diag:formatters (std::formatter specializations; v0.6.0 removes time_point)
│       │   └── [Planned]                  # v0.9.0: deadlock, metrics
│       │
│       ├── manager/                       # mthread.manager (optional leaf, MTHREAD_ENABLE_MANAGER=ON; M1-M2, M4)
│       │   ├── manager.cppm.in            # Template gating :coro via @MTHREAD_MANAGER_CORO_EXPORTS@
│       │   ├── manager.cpp                # manager_abi_version() & owner id generator
│       │   ├── topology.cppm              # topology_policy::partition_cores, resolve_topology_options()
│       │   ├── options.cppm               # manager_options & validation
│       │   ├── tracking.cppm              # In-flight tracking, coro_runs/coro_idle, scope_registry & wait_idle*
│       │   ├── admission.cppm             # task_class concurrency-cap admission tokens (incl. stop_token & close_stop)
│       │   ├── shutdown.cppm              # Join-Before-Stop close(), stop(), shutdown_in(deadline)
│       │   ├── coro.cppm                  # mthread.manager:coro (M4; enabled when MTHREAD_ENABLE_CORO=ON)
│       │   ├── runtime.cppm               # manager runtime, pool adoption, run_blocking(), M4 helpers & escape hatches
│       │   └── [Planned v0.6.0]           # basic_manager.hpp (private cross-target policy core shared with mthread_sim) + pool_backend.cppm + RAII submit_scope
│       │
│       ├── coro/                          # mthread.coro (optional coroutines, MTHREAD_ENABLE_CORO=ON)
│       │   ├── coro.cppm                  # export module mthread.coro;
│       │   ├── coro.cpp                   # coro_abi_version() & coro_scheduler::from_pool() (private drop guard)
│       │   ├── coro_timer.cpp             # Lazy standalone timer thread (<= 24h Bionic cap, Win32 DLL-safe detach)
│       │   ├── co_task.cppm               # co_task<T>, this_coro::stop_token(), drop-safe coro_scheduler, task<T> awaiter
│       │   ├── async_scope.cppm           # async_scope, async_scope_ref
│       │   ├── sync_wait.cppm             # sync_wait / sync_wait_in
│       │   ├── stream.cppm                # bounded drain-on-close stream<T> [Planned v0.6.0: async_queue.cppm]
│       │   ├── async_lock.cppm            # intrusive async_lock / async_lock_guard
│       │   ├── async_limit.cppm           # intrusive async_limit / async_limit_guard
│       │   ├── async_event.cppm           # intrusive manual-reset async_event
│       │   ├── strand.cppm                # FIFO strand with cooperative budget & inline drain
│       │   ├── combinators.cppm           # lazy when_all, when_any, then, transfer
│       │   └── [Planned v0.6.0]           # waiter_detail.hpp (cancellable_wait_queue + timed_stop_awaiter_base) + out-of-line async_sync.cpp / async_scope.cpp / strand.cpp
│       │
│       └── [Planned Sub-Modules]
│           ├── manager/ [extensions]      # v0.7.0 M5: io; v0.8.0 M6: par; v0.9.0 M7: diag, opt. M8: state
│           ├── par/                       # mthread.par (v0.8.0: partitioner, algorithms, mdspan, task_graph)
│           └── io/                        # mthread.io (v0.7.0: timer, buffer, driver, linux_uring/epoll, bsd_kqueue, win_iocp, tcp, udp, dns, signal, file, ipc, process) + mthread.sim.io (v0.7.0)
│
├── tests/
│   ├── CMakeLists.txt
│   ├── unit/
│   │   ├── test_bootstrap.cpp
│   │   ├── test_layout.cpp
│   │   ├── test_core.cpp
│   │   ├── test_sync.cpp
│   │   ├── test_exec.cpp
│   │   ├── test_memory.cpp
│   │   ├── test_coro.cpp
│   │   ├── test_coro_alloc.cpp
│   │   ├── test_sim.cpp
│   │   ├── test_sim_manager_parity.cpp
│   │   ├── test_manager.cpp
│   │   ├── test_manager_parity.cpp
│   │   ├── test_manager_shared_scenarios.cpp
│   │   ├── test_death.cpp
│   │   ├── run_death_test.cmake
│   │   ├── test_update_example.cpp
│   │   └── test_no_except_parity.cpp
│   ├── sim/
│   │   ├── CMakeLists.txt
│   │   ├── test_coro_fairness.cpp         # Deterministic coroutine/strand/async_scope fairness suite
│   │   └── test_sim_sweep.cpp             # 10,000-seed deterministic cancel/fault/manager-shutdown sweep
│   ├── model_check/
│   │   ├── litmus_chase_lev.cpp           # Shared-header Chase-Lev litmus (CTest + GenMC)
│   │   ├── litmus_eventcount.cpp          # Shared-header eventcount litmus (CTest + GenMC)
│   │   ├── litmus_eventcount_multi.cpp    # Shared-header 2-consumer eventcount litmus (CTest + GenMC)
│   │   ├── litmus_spsc.cpp                # Shared-header SPSC ring litmus (CTest + GenMC)
│   │   └── litmus_oneshot.cpp             # Shared-header oneshot state machine litmus (CTest + GenMC)
│   ├── compile_fail/
│   │   ├── CMakeLists.txt
│   │   ├── compile_fail_cases.cpp
│   │   └── run_compile_fail.cmake
│   ├── fuzz/
│   │   ├── CMakeLists.txt
│   │   ├── fuzz_chase_lev.cpp             # LibFuzzer harness for dynamic Chase-Lev deque growth & conservation
│   │   └── fuzz_queue.cpp                 # LibFuzzer harness for queue<T> oracle & concurrent schedules
│   ├── install_consumer/
│   │   ├── CMakeLists.txt                 # Standalone find_package(Mthread CONFIG REQUIRED) verification
│   │   └── main.cpp                       # Exercises import mthread; and exported mthread_on_assert_fail
│
├── specs/                                 # TLA+ proofs (chase_lev_deque, eventcount, async_scope_teardown)
├── benchmarks/                            # bench_pool_scaling, bench_latency_contention (bench_timers planned v0.7.0)
├── [Planned] packaging/                   # conanfile.py, vcpkg/portfile.cmake, mthread.cps.in
├── [Planned] docs/                        # API docs finalized at v0.10.0
│
├── examples/
│   ├── CMakeLists.txt
│   ├── README.md
│   ├── 01_tasks_and_cancellation.cpp
│   ├── 02_worker_pool.cpp
│   ├── 03_sync_primitives.cpp
│   ├── 04_producer_consumer_queue.cpp
│   ├── 05_manager_and_channels.cpp
│   ├── 06_deterministic_sim.cpp
│   ├── 07_coroutines_and_scopes.cpp
│   └── 08_memory_reclamation.cpp
│
└── scripts/
    ├── CheckCacheLines.py                 # Cache-line layout & .cppm module hygiene audit
    ├── CheckHygiene.py                    # Text hygiene (.editorconfig / .gitattributes) & clang-format-21 checker/fixer
    ├── CheckVersionSync.py                # VERSION-to-docs & roadmap API-compat sync validator
    ├── RunModelCheck.py                   # TLC (runtime-generated .cfg) & GenMC (-std=c++23) runner
    ├── RunTidy.py                         # Parallel clang-tidy runner (dev/no-except/bench/fuzz routing)
    ├── Verify.py                          # Unified build/test/install/example verification runner
    └── check_manager_imports.py           # Enforces public-module-only imports & zero virtuals in mthread.manager
```

## 2. Design Rationale — Ergonomic Surface Over Systems Internals

| Layer | Public Primitives | Concrete Problem Solved |
|---|---|---|
| Core Vocabulary (`mthread.core`) | `error`, `errc`, `result<T>`, `ok`/`fail`, `clock`/`duration`/`time_point`, `stopwatch`, `deadline` | 1-byte lock-free value errors (`std::expected<T, error>`), core formatters, elapsed timers, and shareable saturating deadlines. |
| Cooperative Cancellation (`mthread.core:stop`) | `stop_source`, `stop_token`, `stop_hook` | Reference-counted copyable tokens with `.sleep(deadline)`, `.check()`, `.on_request()` RAII hooks, and mutex-ordered wakeups. |
| RTTI-Safe Callable Erasure (`mthread.fn`) | `fn::unique_fn` (private support module) | Replaces `std::function` so tasks and stop hooks support move-only lambdas/arguments with 48B inline SBO and zero vtable/RTTI cross-DSO issues. |
| Synchronization (`mthread.sync`) | `lock`/`lock_guard`, `rw_lock`/`read_guard`/`write_guard`, `guarded<T>`, `limit`/`limit_guard`, `latch`, `barrier`, `sharded_counter`, `queue<T>`, `spsc_{sender,receiver}`, `oneshot_{sender,receiver}`, `watch_{sender,receiver}`, `event` | Move-only handles with deadline-first `_in`/`try_*` operations, writer-preferring RW locking, `guarded<T>` state protection, counting semaphores, atomic latches/barriers, cache-aligned counters, close-draining MPMC/SPSC/oneshot/watch channels, and `result<void>` events. |
| Execution (`mthread.exec`) | `spawn`, `task<T>`, `task_scope`, `scoped_task<R>`, `thread_scope`, `worker_pool`, `priority`, `affinity_policy` | Dedicated tasks with RAII cancel-and-join, structured concurrency scopes, GMF OS thread spawning (`resource_exhausted` even under `-fno-exceptions`), Chase-Lev work-stealing pool with 3-hop LIFO fast-slot, sharded priority lanes with aging, `eventcount` parking, and core-range affinity (`affinity_offset`/`affinity_count`). |
| Memory (`mthread.memory`, optional) | `slab_allocator`, `ebr_domain`/`ebr_guard`, `hazard_domain`/`hazard_guard<T>` | Move-only lock-free slab allocation (64B–1024B classes, MPSC remote-free inbox, orphan cleanup), 3-epoch reclamation, and Michael (2004) hazard pointers with off-lock deletion and `-fno-exceptions` parity. |
| Coroutines (`mthread.coro`, optional) | `co_task<T>`, `coro_scheduler`, `async_scope`/`async_scope_ref`, `sync_wait`/`sync_wait_in`, `stream<T>`, `async_lock`, `async_limit`, `async_event`, `strand`, `when_all`/`when_any`/`then`/`transfer` | Lazy symmetric-transfer coroutines with intrusive zero-allocation waiters, cooperative budgeting, structured coroutine teardown, and `-fno-exceptions` parity. |
| Simulation (`mthread.sim`, optional) | `sim_clock`, `fault_policy`, `sim_scheduler`, `sim_task<T>`, `sim_trace_event`, `sim_manager` (M3–M4) | Zero-global-state single-threaded deterministic scheduling (`splitmix64` + `xoshiro128++`), integer ppm fault injection, bit-identical traces, and `sim_manager` mirroring `mthread::manager` without importing it. |
| Diagnostics (`mthread.diag`, optional) | `stack_frame`, `stacktrace`, `std::formatter` specializations | Exception-free stack capture (`std::stacktrace`, `_Unwind_Backtrace` + `dladdr()`, `CaptureStackBackTrace`, or empty stub fallback) and formatting for core/exec/diag types. |
| Manager (`mthread.manager`, optional leaf) | `manager`, `manager_options`, `topology_policy`, `task_class` | Opt-in policy layer built solely on public modules: `worker_pool` adoption, core-range partitioning, blocking pool, tracked submission & `wait_idle*()`, concurrency-cap admission, `close()`/`stop()`/`shutdown_in()`, M4 `run(co_task<T>)`/`strand()`/`async_scope()`, and escape hatches. |

## 3. Architectural Micro-Details

### A. Dotted Sub-Modules & `import std;` Architecture
- **Named Sub-Modules & Private Support Modules**: Public subsystems (`mthread.core`, `mthread.sync`, `mthread.exec`, optional `mthread.memory`, optional `mthread.coro`, optional `mthread.sim`, optional `mthread.diag`, optional leaf `mthread.manager`) are re-exported by the umbrella `export module mthread;`. Every module with compiled exports (`time`, `fn`, `core`, `sync`, `exec`, `memory`, `coro`, `sim`, `diag`, `manager`, `mthread`) defines its `mthread::abi::*_abi_version()` anchor in a separate `.cpp` implementation unit (avoiding `module :private;`, which GCC 15 rejects, and ensuring Windows `BUILD_SHARED_LIBS=ON` emits `.lib` import libraries). Cross-module internal helpers live in flat, non-re-exported modules (`mthread.time`, `mthread.fn`, `mthread.wait`, `mthread.os`) imported via plain `import` (never `export import`). Single-module helpers stay unexported with module linkage (`[module.reach]`).
- **Contract Trap**: `MTHREAD_ASSERT` / `MTHREAD_REQUIRE` call `extern "C" mthread_on_assert_fail(...)` declared in `include/mthread/macros.hpp` and defined in `src/mthread/core/core.cpp` (zero C++ internal namespace exposed).
- **Transitive Core Visibility**: Every sub-module above `mthread.core` does `export import mthread.core;` so consumers importing any sub-module get `result<T>`, `error`, `deadline`, `stop_token`, `MTHREAD_ASSERT`, and `MTHREAD_REQUIRE`.
- **Acyclic Exec Partitions**: `:scope` imports `:task` and forward-declares pool internals; `:worker_pool` imports `:scope`.
- **Strict `import std;` & GMF Quarantine**: Public `.cppm` interfaces import `std` (never `std.compat` or C/OS headers). `.cppm` GMFs (`module;`) may `#include <mthread/macros.hpp>` solely for preprocessor macros. Platform/OS headers live strictly inside `.cpp` GMFs.
- **Explicit `inline` Rule**: Non-template, non-`constexpr` member functions defined in-class inside `.cppm` carry explicit `inline` to avoid hidden-visibility linker issues under `BUILD_SHARED_LIBS=ON`.

### B. Pimpl & Non-Polymorphic Shared-State Discipline
- **Opaque Pimpl States & OS Thread Launch**: `stop_state`, `lock_state`, `limit_state`, `event_state`, `scope_state`, `pool_shared`, and `os_thread::impl` are forward-declared in `.cppm` and defined solely inside `.cpp` via `MTHREAD_*_API` entry points, keeping mutexes, condition variables, and `<pthread.h>`/`<windows.h>` out of module interfaces.
- **Non-Polymorphic Task State**: `task_shared_base` uses zero `virtual` functions; `std::make_shared<task_shared<T>>()` stores the full deleter in `std::shared_ptr`'s control block so `-fno-rtti` libraries link cleanly with RTTI-enabled consumers.
- **Strict Lock Ordering & Destructor Safety**:
  - Blocking calls always construct `stop_hook` **before** locking any internal mutex (`hook -> mtx -> cv.wait -> ~lk -> ~hook`).
  - `worker_pool` lock order is strictly `pool_shared::mtx -> task_shared_base::mtx`, never reversed; discarded tasks and cancelled items are always dropped outside `pool_shared::mtx` so user destructors cannot deadlock the pool.
  - `worker_pool` handles are move-only and shut down in `~worker_pool()`, while worker threads hold `std::shared_ptr<pool_shared>` with no reference cycle back to handles.

### C. Implemented `v0.3.0`–`v0.5.3` & Planned Refactor / Extension Architecture (`v0.5.4` – `v0.10.0`)
- **API Conventions & Proposals:** Defined once in [roadmap.md](roadmap.md) (do not duplicate convention prose here).
- **Planned `v0.6.0` Clean-Code Architecture Rewrite & Decomposition:** Beyond splitting monoliths (`exec.cpp` into 8 `.cpp` units incl. `schedule_state.cpp` and `pool_timer.cpp`, `sync.cpp` into per-primitive units + `sync_wait_internal.hpp`, `sim/scheduler.cppm` into `sim_rng.hpp`/`sim_task.cppm`/`sim_scheduler.{cppm,cpp}`), `v0.6.0` rewrites overloaded abstractions around single-responsibility boundaries (see Section 3.D below), extracts `memory/{retire_list,tls_domain_cache}.hpp` and `coro/waiter_detail.hpp` (`cancellable_wait_queue`), replaces duplicated `sim/manager.cppm` logic with a thin `sim_backend.cppm` adapter over private cross-target `src/mthread/manager/basic_manager.hpp`, and exports `chrono_duration`, `saturating_duration`, `saturating_deadline`, `is_result_v`, and `unwrap_result_t` from `mthread.core`.
- **No Duplicate Public Names:** `queue<T>` remains the single public MPMC channel name; `co_task<T>` remains the single coroutine task type (implemented in `v0.5.0`, with an awaiter adapter for `mthread::task<T>`); `stream<T>` is planned to be renamed to `async_queue<T>` in `v0.6.0`.
- **Optional Leaf Policy Layer (`mthread.manager`, M1–M2 & M4 implemented across `v0.3.0`–`v0.5.3`, Decision #15):** Topmost optional module (gated by `MTHREAD_ENABLE_MANAGER`, default `ON`; never imported by any other Mthread module; enforced in CI by `scripts/check_manager_imports.py`). Imports public modules only — never `mthread.{time,fn,wait,os}` or private headers (`chase_lev.hpp`, `eventcount.hpp`, `spsc_ring.hpp`, `oneshot_ctrl.hpp`) — contains zero `virtual`s, preserves `-fno-exceptions -fno-rtti` parity, and exposes escape hatches (`compute()`, `blocking()`, `token()`, later `io()` / `timers()`) returning the underlying public objects. Slices that compose optional modules (`sim`, `coro`, `io`, `par`) compile only when the matching `MTHREAD_ENABLE_*` option is also `ON`. In `v0.6.0`, `mthread.sim:manager` stays inside `mthread.sim`, shares `src/mthread/manager/basic_manager.hpp` privately (CMake `PRIVATE` include dir, never installed/exported), and drops its `friend class sim_manager` access by composing public `sim_scheduler::as_coro_scheduler()` and `make_sim_task_pair<T>()`, enforced by tightened `scripts/check_manager_imports.py` rules forbidding `sim_detail::` and `friend class sim_manager` in `sim/manager*`. See [roadmap.md](roadmap.md#mthreadmanager-design-charter-decision-15) for the Charter and M1–M9 slices.
- **Backend Quarantine:** Thread affinity (`src/mthread/os/affinity.cpp`), stacktrace unwinding (`src/mthread/diag/stacktrace.cpp`), and future OS I/O backends (`linux_uring.cpp`, `linux_epoll.cpp`, `bsd_kqueue.cpp`, `win_iocp.cpp`) isolate all platform headers inside `.cpp` GMFs; `mthread.io:driver` exposes pure-C++23 completion contracts mirrored by `mthread.sim.io`.
- **Shared Weak-Memory Harnesses *(CI verified on GenMC `v0.20.0` + TLC)*:** Because GenMC does not consume C++23 `import std;` modules directly, atomic state machines live in private CMake-scoped headers (`src/mthread/exec/{chase_lev,eventcount}.hpp` and `src/mthread/sync/{spsc_ring,oneshot_ctrl}.hpp`, never installed or exported), compiled by both library units and `tests/model_check/` litmus tests (`<pthread.h>`, namespace-scope `ctx`, no-op `mc_yield()`, explicit slot init under `MTHREAD_GENMC_SINGLE_SHOT`) via `scripts/RunModelCheck.py`.

### D. `v0.6.0` Clean-Code Architecture Invariants (Decisions #27–#31)

To keep Mthread maintainable as `mthread.io` (`v0.7.0`) and `mthread.par` (`v0.8.0`) land, the `v0.6.0` rewrite enforces four structural invariants inspired by Clean Code (Stroustrup, Booch, Feathers, Cunningham):

1. **Single-Responsibility Handles & Executor Separation (Decision #28):**
   - `task<T>` owns *only* one-shot completion state (result storage, cancellation link, completion waiters). `mthread::spawn()` isolates OS-thread ownership in a thin non-virtual side-state invoked via a `void (*join_fn)(task_shared_base*) noexcept` pointer so pooled tasks never carry `os_thread`.
   - `run_every()` returns a dedicated move-only `schedule_handle` (`cancel()`, `active()`, RAII cancel on drop) rather than overloading `task<void>` with `is_repeating = true`.
   - Delayed and repeating timer scheduling lives behind an explicit `pool_timer` boundary, keeping `worker_pool` focused strictly on Chase-Lev work-stealing and priority injection lanes.
2. **Unified Policy Core — One State Machine for Real & Simulated Managers (Decision #29):**
   - `mthread.manager` and `mthread.sim:manager` share a single zero-virtual, concept-parameterized policy engine in private cross-target header `src/mthread/manager/basic_manager.hpp` (never installed/exported; `mthread.sim` stays independent of `mthread.manager`) composed strictly from public APIs (`pool_backend` / `sim_backend`).
   - Admission precedence (`cancelled > closed > timed_out`), `in_flight` accounting, scope-registry pruning, and Join-Before-Stop teardown are implemented once and correspond 1-to-1 with `specs/async_scope_teardown.tla`.
3. **Prose-First `.cppm` Interfaces & Declarative Coroutine Wait Queue (Decision #30):**
   - Every public `.cppm` file is structured to be read top-to-bottom in under a minute: exported public API declarations first, non-template implementations out-of-line in `.cpp` units, and template plumbing quarantined in private `:detail` partitions.
   - `task_shared_base` and `manager_state` replace ad-hoc boolean flag mutations with named state-transition functions matching their formal specifications.
   - All coroutine synchronization primitives (`async_event`, `async_lock`, `async_limit`, `async_queue`) compose a single verified `cancellable_wait_queue` (`src/mthread/coro/waiter_detail.hpp`) instead of duplicating intrusive unlink/timer/cancellation boilerplate.
4. **Type-Enforced Invariants & Zero-Surprise API Surface (Decisions #27, #31):**
   - Debug builds enforce lock-ordering rules (`stop_hook` before mutex; `pool_shared::mtx -> task_shared_base::mtx`) via `src/mthread/core/lock_order.hpp`, and manager submission uses an RAII `submit_scope` token so unbalanced `in_flight` counters cannot compile or silently drift.
   - All non-blocking `try_*` operations speak `result<T>` (`errc::would_block`, `errc::closed`, `errc::misuse`), all fallible `run*` operations speak `result<task<R>>`, and `.clang-tidy` + `scripts/CheckHygiene.py` enforce the **Readability & Complexity** promotion gate alongside a 1-page Contributor Reading Path in `CONTRIBUTING.md`.
