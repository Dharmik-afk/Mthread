# Mthread Modules-First Architecture Blueprint

## 1. Repository Layout (Implemented & Planned)

```text
Mthread/
├── .github/
│   ├── CODEOWNERS
│   └── workflows/
│       ├── ci-matrix.yml                  # Linux/macOS/Windows × Clang 19.1+ / GCC 15+(16+ macOS) / MSVC 14.36+ (Ninja)
│       ├── ci-sanitizers.yml              # TSan, ASan+UBSan+LSan, and -fno-exceptions builds
│       ├── ci-layout-audit.yml            # test_layout + scripts/check_cache_lines.py cache-line audit
│       ├── [Planned] ci-model-check.yml   # GenMC / CDSChecker weak-memory runs + TLC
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
│   └── MthreadConfig.cmake.in
│
├── include/                               # ONLY preprocessor macros (modules cannot export macros)
│   └── mthread/
│       ├── macros.hpp                     # Per-target MTHREAD_*_API, MTHREAD_ASSERT, MTHREAD_CO_TRY[_VOID]
│       └── version.hpp.in                 # Configured MTHREAD_VERSION_* macros (zero standard headers)
│
├── plan/
│   ├── README.md
│   ├── roadmap.md
│   ├── architecture.md
│   └── implementation-guide.md
│
├── src/
│   └── mthread/
│       ├── mthread.cppm.in                # Umbrella module: export module mthread;
│       ├── mthread.cpp                    # Umbrella ABI symbol (clean Windows DLL import lib)
│       │
│       ├── core/                          # mthread.core (zero internal Mthread dependencies)
│       │   ├── core.cppm                  # export module mthread.core;
│       │   ├── core.cpp                   # on_assert_fail() & optional error_exception helpers
│       │   ├── detail_cache_line.cppm     # mthread.core:cache_line (cache_aligned<T>, cpu_pause/yield)
│       │   ├── detail_arch.cpp            # GMF intrinsics (x86 _mm_pause, ARM yield)
│       │   ├── time.cppm                  # mthread.core:time (clock, duration, time_point, saturating_deadline)
│       │   ├── result.cppm                # mthread.core:result (1-byte error/errc, result<T>, ok/fail)
│       │   ├── detail_unique_fn.cppm      # mthread.core:unique_fn (RTTI-safe move-only 48B SBO callable)
│       │   ├── stop.cppm                  # mthread.core:stop (stop_source, stop_token, stop_hook, wait_options)
│       │   └── stop.cpp                   # Pimpl stop_state state machine & wakeup hooks
│       │
│       ├── sync/                          # mthread.sync (blocking synchronization & bounded channels)
│       │   ├── sync.cppm                  # export module mthread.sync;
│       │   ├── sync.cpp                   # sync_abi_version() + pimpl lock/limit/event state
│       │   ├── lock.cppm                  # mthread.sync:lock (lock, lock_guard, make_lock)
│       │   ├── limit.cppm                 # mthread.sync:limit (limit, limit_guard, make_limit)
│       │   ├── queue.cppm                 # mthread.sync:queue (queue<T>, make_queue<T>)
│       │   └── event.cppm                 # mthread.sync:event (event, make_event)
│       │
│       ├── exec/                          # mthread.exec (tasks & worker pools)
│       │   ├── exec.cppm                  # export module mthread.exec;
│       │   ├── exec.cpp                   # exec_abi_version(), task_shared_base, min-heap + priority aging pool
│       │   ├── task.cppm                  # mthread.exec:task (task<T>, task_state, run)
│       │   └── worker_pool.cppm           # mthread.exec:worker_pool (worker_pool, pool_state, priority, workers)
│       │
│       ├── diag/                          # mthread.diag (diagnostics & formatters)
│       │   ├── diag.cppm                  # export module mthread.diag;
│       │   ├── diag.cpp                   # diag_abi_version()
│       │   └── formatters.cppm            # mthread.diag:formatters (std::formatter specializations)
│       │
│       └── [Planned Sub-Modules]
│           ├── memory/                    # mthread.memory (slab, ebr, hazard_ptr, pmr)
│           ├── coro/                      # mthread.coro (co_awaitable tasks, async_scope, sync_wait, stream)
│           ├── par/                       # mthread.par (partitioners, parallel algorithms, mdspan, task_graph)
│           ├── io/                        # mthread.io (timing wheel, buffers, tcp, udp, dns, file, ipc, process)
│           └── sim/                       # mthread.sim + mthread.sim.io (deterministic replay & fault injection)
│
├── tests/
│   ├── CMakeLists.txt
│   ├── unit/
│   │   ├── test_bootstrap.cpp
│   │   ├── test_layout.cpp
│   │   ├── test_core.cpp
│   │   ├── test_sync.cpp
│   │   ├── test_exec.cpp
│   │   └── test_no_except_parity.cpp
│   └── compile_fail/
│       ├── CMakeLists.txt
│       ├── compile_fail_cases.cpp
│       └── run_compile_fail.cmake
│
├── examples/
│   ├── CMakeLists.txt
│   ├── 01_tasks_and_cancellation.cpp
│   ├── 02_worker_pool.cpp
│   ├── 03_sync_primitives.cpp
│   └── 04_producer_consumer_queue.cpp
│
└── scripts/
    └── check_cache_lines.py
```

## 2. Design Rationale — Ergonomic Surface Over Systems Internals

| Layer | Public Primitives | Concrete Problem Solved |
|---|---|---|
| Core Vocabulary (`mthread.core`) | `error`, `errc`, `result<T>`, `ok`/`fail`, `clock`/`duration`/`time_point` | 1-byte lock-free value errors (`std::expected<T, error>`) with zero exception overhead and strict chrono typing. |
| Cooperative Cancellation (`mthread.core:stop`) | `stop_source`, `stop_token`, `stop_hook`, `wait_options` | Reference-counted copyable tokens with `.sleep()`, `.check()`, `.on_request()` RAII hooks, and uniform timeout+stop cancellation across every blocking call. |
| RTTI-Safe Callable Erasure (`mthread.core:unique_fn`) | `core::detail::unique_fn` | Replaces `std::function` so tasks and stop hooks support move-only lambdas/arguments with 48B inline SBO and zero vtable/RTTI cross-DSO issues. |
| Synchronization (`mthread.sync`) | `lock`/`lock_guard`, `limit`/`limit_guard`, `queue<T>`, `event` | RAII mutual exclusion with same-thread `misuse` detection, counting semaphores, bounded close-draining queues (including move-only and non-default-constructible `T`), and manual-reset events. |
| Execution (`mthread.exec`) | `run`, `task<T>`, `workers`, `worker_pool`, `priority` | Dedicated tasks with RAII join-on-drop (`mthread::run`) and multi-worker pools supporting priority + aging (`100ms`/`250ms`), `run_after`, `run_at`, `run_every`, graceful `close()`, and immediate `stop()`. |

## 3. Architectural Micro-Details

### A. Dotted Sub-Modules & `import std;` Architecture
- **Named Sub-Modules**: Each subsystem is an independent named module (`mthread.core`, `mthread.sync`, `mthread.exec`, `mthread.diag`) backed by its own CMake library target (`mthread::core`, `mthread::sync`, `mthread::exec`, `mthread::diag`). Umbrella `export module mthread;` (`mthread::mthread`) re-exports all enabled sub-modules.
- **Transitive Core Visibility**: Every sub-module above `mthread.core` does `export import mthread.core;` so consumers importing any sub-module get `result<T>`, `error`, `stop_token`, `wait_options`, and `MTHREAD_ASSERT`.
- **Strict `import std;` & GMF Quarantine**: Public `.cppm` interfaces import `std` (never `std.compat` or C/OS headers). `.cppm` GMFs (`module;`) may `#include <mthread/macros.hpp>` solely for preprocessor macros. Platform/OS headers live strictly inside `.cpp` GMFs.
- **Explicit `inline` Rule**: Non-template, non-`constexpr` member functions defined in-class inside `.cppm` carry explicit `inline` to avoid hidden-visibility linker issues under `BUILD_SHARED_LIBS=ON`.

### B. Pimpl & Non-Polymorphic Shared-State Discipline
- **Opaque Pimpl States**: `stop_state`, `lock_state`, `limit_state`, `event_state`, and `pool_shared`/`pool_lifetime` are forward-declared in `.cppm` and defined solely inside `.cpp` via `std::shared_ptr` + `MTHREAD_*_API` entry points, keeping mutexes, condition variables, and thread vectors out of module interfaces.
- **Non-Polymorphic Task State**: `task_shared_base` uses zero `virtual` functions; `std::make_shared<task_shared<T>>()` stores the full deleter in `std::shared_ptr`'s control block so `-fno-rtti` libraries link cleanly with RTTI-enabled consumers.
- **Strict Lock Ordering & Destructor Safety**:
  - Blocking calls always construct `stop_hook` **before** locking any internal mutex (`hook -> mtx -> cv.wait -> ~lk -> ~hook`).
  - `worker_pool` lock order is strictly `pool_shared::mtx -> task_shared_base::mtx`, never reversed; discarded tasks and cancelled items are always dropped outside `pool_shared::mtx` so user destructors cannot deadlock the pool.
  - `pool_lifetime` is held only by `worker_pool` handles (never by worker threads), breaking the worker reference cycle so dropping the last `worker_pool` automatically shuts down and joins workers.
