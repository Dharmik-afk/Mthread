# Mthread Modules-First Architecture Blueprint

## 1. Full Target Repository Tree

```text
Mthread/
├── .github/
│   ├── CODEOWNERS
│   └── workflows/
│       ├── ci-matrix.yml                  # Linux/macOS/Windows × Clang 19.1+ / GCC 15+(16+ macOS) / MSVC 14.36+ (Ninja)
│       ├── ci-sanitizers.yml              # TSan, ASan+UBSan+LSan, and -fno-exceptions builds
│       ├── ci-model-check.yml             # GenMC / CDSChecker exhaustive C++ memory-model runs + TLC
│       ├── ci-layout-audit.yml            # test_layout + scripts/check_cache_lines.py cache-line audit
│       ├── ci-stress-nightly.yml          # Long-running lock-free ABA, fuzzing & sim-seed sweeps
│       └── release.yml                    # ABI diff, tarball, vcpkg/Conan/CPS publishing
├── .clang-format                          # C++23 module-aware formatting rules
├── .clang-tidy                            # bugprone, concurrency, performance, modernize
├── .editorconfig
├── .gitattributes                         # Strict LF enforcement across scripts & CMake files
├── .gitignore                             # build/, _deps/, .cache/, *.pcm, *.bmi, *.gcm
├── VERSION                                # Single SemVer source of truth (CMAKE_CONFIGURE_DEPENDS)
├── CMakeLists.txt                         # CMake 4.5+, C++23, FILE_SET CXX_MODULES, modular targets
├── CMakePresets.json                      # Ninja-only presets: dev, release, tsan, asan, no-except, fuzz, bench
├── CONTRIBUTING.md
├── SECURITY.md
├── LICENSE                                # Apache-2.0 WITH LLVM-exception
├── README.md
├── CHANGELOG.md
├── tsan.supp                              # Minimal OS/driver suppressions
│
├── cmake/
│   ├── CompilerWarnings.cmake             # Strict warnings, -Werror in CI, NO_WERROR option for external test runners
│   ├── Sanitizers.cmake                   # TSan / ASan / UBSan / MSan / LibFuzzer wiring & Android Bionic probes
│   ├── StdModuleConfig.cmake              # Ninja guard, compiler versions, import std; metadata verification
│   ├── PlatformBackends.cmake             # Probes liburing, epoll, kqueue, IOCP, libnuma, arch intrinsics
│   ├── FeatureOptions.cmake               # MTHREAD_NO_EXCEPTIONS, MTHREAD_ENABLE_IO/DIAG, std feature probes
│   └── MthreadConfig.cmake.in             # Exports CMake targets + installed CXX_MODULES metadata
│
├── include/                               # ONLY preprocessor macros (modules cannot export macros)
│   └── mthread/
│       ├── macros.hpp                     # Per-target MTHREAD_*_API, MTHREAD_ASSERT, MTHREAD_CO_TRY[_VOID]
│       └── version.hpp.in                 # Configured MTHREAD_VERSION_* macros (zero standard headers)
│
├── plan/                                  # Version-controlled roadmap, architecture & implementation guides
│   ├── README.md
│   ├── roadmap.md
│   ├── architecture.md
│   └── implementation-guide.md
│
├── src/                                   # Modules-first layout: .cppm (interfaces) & .cpp (impls)
│   └── mthread/
│       ├── mthread.cppm.in                # Umbrella module: export module mthread; (re-exports enabled sub-modules)
│       ├── mthread.cpp                    # Umbrella ABI symbol (ensures clean Windows DLL import lib)
│       │
│       ├── core/                          # mthread.core (zero internal Mthread dependencies)
│       │   ├── core.cppm                  # export module mthread.core;
│       │   ├── core.cpp                   # steady_clock(), error messaging/exception bridge, on_assert_fail()
│       │   ├── concepts.cppm              # mthread.core:concepts
│       │   ├── result.cppm                # mthread.core:result (8-byte error + std::expected + optional exception bridge)
│       │   ├── stop_token.cppm            # mthread.core:stop_token (zero-alloc inplace_stop_source + std_stop_bridge)
│       │   ├── stop_token.cpp             # Out-of-line inplace_stop_source state machine
│       │   ├── clock.cppm                 # mthread.core:clock (RTTI-safe clock_source ops-table shared by sim and io)
│       │   ├── context.cppm               # mthread.core:context (immutable task_context + TLS thread guards)
│       │   ├── context.cpp                # DSO-safe thread_local task_context::current() & guards
│       │   ├── detail_cache_line.cppm     # mthread.core:cache_line (cache_aligned<T>, cpu_pause/yield, assert hook)
│       │   ├── detail_intrusive.cppm      # mthread.core:intrusive (spin_backoff, intrusive slist/dlist)
│       │   └── detail_arch.cpp            # GMF intrinsics (x86 _mm_pause, ARM yield)
│       │
│       ├── memory/                        # mthread.memory (allocators & lock-free SMR)
│       │   ├── memory.cppm                # export module mthread.memory;
│       │   ├── slab_allocator.cppm        # mthread.memory:slab (64B-1KB thread-local slabs)
│       │   ├── slab_allocator.cpp         # Slab refill, lock-free MPSC remote-free inbox, OS page backing
│       │   ├── pmr_bridge.cppm            # mthread.memory:pmr (std::pmr::memory_resource adapters)
│       │   ├── ebr.cppm                   # mthread.memory:ebr (Epoch-Based Reclamation)
│       │   ├── ebr.cpp                    # Global epoch counter, thread-local retire lists
│       │   └── hazard_ptr.cppm            # mthread.memory:hazard_ptr (Bounded-memory SMR)
│       │
│       ├── exec/                          # mthread.exec (execution engine, scheduling & bounded P2300 senders)
│       │   ├── exec.cppm                  # export module mthread.exec;
│       │   ├── scheduler.cppm             # mthread.exec:scheduler (inline, pool, priority, shutdown modes)
│       │   ├── thread_pool.cppm           # mthread.exec:thread_pool (work-stealing + priority lanes + blocking pool)
│       │   ├── thread_pool.cpp            # std::jthread workers, LIFO slot, xoshiro128++ steal loop
│       │   ├── blocking_pool.cpp          # Elastic pool with idle-timeout reaping
│       │   ├── strand.cppm                # mthread.exec:strand (lock-free serialized execution on a pool)
│       │   ├── sender.cppm                # mthread.exec:sender (bounded P2300 connect/start/operation_state)
│       │   ├── combinators.cppm           # mthread.exec:combinators (just, then, let_value, when_all, when_any, transfer, bulk)
│       │   ├── budget.cppm                # mthread.exec:budget (Tokio-style cooperative preemption quota)
│       │   ├── detail_deque.cppm          # mthread.exec:deque (Chase-Lev deque + 3-hop LIFO fast-slot)
│       │   ├── detail_eventcount.cppm     # mthread.exec:eventcount (lost-wakeup-free parking)
│       │   └── detail_affinity.cpp        # GMF quarantine: sched_setaffinity(gettid()) / pthread_setaffinity_np / NUMA
│       │
│       ├── coro/                          # mthread.coro (C++23 coroutine layer & structured concurrency)
│       │   ├── coro.cppm                  # export module mthread.coro;
│       │   ├── task.cppm                  # mthread.coro:task (lazy symmetric-transfer task<T>, slab-allocated)
│       │   ├── async_scope.cppm           # mthread.coro:async_scope (nursery using inplace_stop_source)
│       │   ├── stream.cppm                # mthread.coro:stream (backpressured async_generator<T>)
│       │   ├── async_drop.cppm            # mthread.coro:async_drop (uncancellable / co_finally helpers)
│       │   └── sync_wait.cppm             # mthread.coro:sync_wait (sync main() entry bridge)
│       │
│       ├── sync/                          # mthread.sync (synchronization, lock-free primitives & channels)
│       │   ├── sync.cppm                  # export module mthread.sync;
│       │   ├── synchronized.cppm          # mthread.sync:synchronized (owning Mutex/RwLock guard API)
│       │   ├── spinlock.cppm              # mthread.sync:spinlock (TTAS / MCS lock)
│       │   ├── seqlock.cppm               # mthread.sync:seqlock (lock-free single-writer/multi-reader snapshots)
│       │   ├── sharded_counter.cppm       # mthread.sync:sharded_counter (per-core striped counters)
│       │   ├── async_mutex.cppm           # mthread.sync:async_mutex (intrusive FIFO waiter queue, zero alloc)
│       │   ├── async_rwlock.cppm          # mthread.sync:async_rwlock (writer-fair suspending rwlock)
│       │   ├── async_cv.cppm              # mthread.sync:async_cv (suspending condition variable)
│       │   ├── async_semaphore.cppm       # mthread.sync:async_semaphore (counting semaphore & bulkhead)
│       │   ├── latch_barrier.cppm         # mthread.sync:latch_barrier (async latch & phase-reusable barrier)
│       │   ├── single_flight.cppm         # mthread.sync:single_flight (concurrent identical work coalescing)
│       │   └── channel/
│       │       ├── channel.cppm           # mthread.sync:channel (re-exports all channel flavors)
│       │       ├── spsc.cppm              # Wait-free bounded ring buffer
│       │       ├── mpmc.cppm              # Bounded Vyukov ring + unbounded EBR segmented queue
│       │       ├── oneshot.cppm           # Single-use lock-free state machine
│       │       └── broadcast.cppm         # Ring-backed broadcast + latest-value watch channel
│       │
│       ├── par/                           # mthread.par (data parallelism & task graphs)
│       │   ├── par.cppm                   # export module mthread.par;
│       │   ├── partitioner.cppm           # mthread.par:partitioner (auto, static, affinity-guided)
│       │   ├── algorithms.cppm            # mthread.par:algorithms (for_each, reduce, transform_reduce, scan, sort)
│       │   ├── mdspan_par.cppm            # mthread.par:mdspan (tiled parallel traversal over std::mdspan)
│       │   └── task_graph.cppm            # mthread.par:task_graph (static/dynamic DAGs, conditional nodes, subgraphs)
│       │
│       ├── io/                            # mthread.io (async OS I/O, timers, IPC & subprocesses)
│       │   ├── io.cppm                    # export module mthread.io;
│       │   ├── io_context.cppm            # mthread.io:context (injectable io_backend + clock_source frontend)
│       │   ├── buffer.cppm                # mthread.io:buffer (vectored span + registered fixed pools)
│       │   ├── timer.cppm                 # mthread.io:timer (sleep_for, interval, timeout)
│       │   ├── timer.cpp                  # O(1) 4-level hierarchical timing wheel
│       │   ├── tcp.cppm                   # mthread.io:tcp (tcp_listener, tcp_stream)
│       │   ├── udp.cppm                   # mthread.io:udp (connected/unconnected datagrams, recvmmsg)
│       │   ├── dns.cppm                   # mthread.io:dns (async hostname resolution)
│       │   ├── file.cppm                  # mthread.io:file (io_uring or blocking_pool fallback)
│       │   ├── ipc.cppm                   # mthread.io:ipc (Unix domain sockets / Windows named pipes)
│       │   ├── process.cppm               # mthread.io:process (async child spawn, stdio pipes, wait)
│       │   ├── signal_set.cppm            # mthread.io:signal (SIGINT/SIGTERM/SIGCHLD)
│       │   └── backend/
│       │       ├── backend.cppm           # Exported mthread.io:driver contract (pure C++23, no OS headers)
│       │       ├── linux_uring.cpp        # PRIVATE GMF: #include <liburing.h> — SQPOLL, registered buffers, multishot
│       │       ├── linux_epoll.cpp        # PRIVATE GMF: #include <sys/epoll.h> — runtime ENOSYS/EPERM fallback
│       │       ├── bsd_kqueue.cpp         # PRIVATE GMF: #include <sys/event.h> — macOS/BSD backend
│       │       └── win_iocp.cpp           # PRIVATE GMF: #include <winsock2.h> — Windows IOCP + RIO
│       │
│       ├── diag/                          # mthread.diag (diagnostics, tracing & observability)
│       │   ├── diag.cppm                  # export module mthread.diag;
│       │   ├── diag.cpp                   # diag_abi_version() shared-library export anchor
│       │   ├── stacktrace.cppm            # mthread.diag:stacktrace (std::stacktrace + fallback)
│       │   ├── deadlock_detector.cppm     # mthread.diag:deadlock (lock-order graph + worker stall watchdog)
│       │   ├── deadlock_detector.cpp
│       │   ├── metrics.cppm               # mthread.diag:metrics (sharded counters, histograms, OTel hook)
│       │   └── formatters.cppm            # mthread.diag:formatters (std::formatter specializations)
│       │
│       └── sim/                           # mthread.sim + mthread.sim.io (deterministic simulation testing)
│           ├── sim.cppm                   # export module mthread.sim;
│           ├── sim_scheduler.cppm         # mthread.sim:scheduler (seeded PRNG interleaver & replayable trace)
│           ├── virtual_clock.cppm         # mthread.sim:clock (implements mthread.core's clock_source)
│           ├── fault_injector.cppm        # mthread.sim:faults (packet drop, partial read/write, EAGAIN, delay)
│           ├── sim_engine.cpp
│           └── sim_io.cppm                # export module mthread.sim.io; (built when MTHREAD_ENABLE_IO=ON)
│
├── specs/                                 # Formal TLA+ verification specs
│   ├── chase_lev_deque.tla
│   ├── eventcount.tla
│   └── async_scope_teardown.tla
│
├── tests/
│   ├── CMakeLists.txt                     # Pinned Mtest (FindPackage/FetchContent) + per-target -fno-exceptions parity
│   ├── unit/
│   ├── sim/
│   ├── stress/
│   ├── model_check/                       # GenMC / CDSChecker C++23 weak-memory tests
│   │   ├── mc_chase_lev.cpp
│   │   ├── mc_eventcount.cpp
│   │   └── mc_oneshot.cpp
│   ├── fuzz/
│   └── compile_fail/
│
├── benchmarks/
│   ├── CMakeLists.txt
│   ├── bench_pool_scaling.cpp
│   ├── bench_slab_vs_malloc.cpp
│   ├── bench_channels.cpp
│   ├── bench_timers.cpp
│   └── bench_io_echo.cpp
│
├── tools/
│   ├── gdb/mthread_printers.py
│   ├── lldb/mthread_formatters.py
│   └── natvis/mthread.natvis
│
├── scripts/
│   ├── check_cache_lines.py
│   └── flamegraph.sh
│
├── packaging/
│   ├── conanfile.py
│   ├── vcpkg/portfile.cmake
│   └── mthread.cps.in
│
├── examples/
│   ├── 01_hello_mthread.cpp
│   ├── 02_structured_nursery.cpp
│   ├── 03_async_http_echo.cpp
│   ├── 04_parallel_mdspan_pipeline.cpp
│   └── 05_deterministic_race_test.cpp
│
└── docs/
    ├── adr/
    ├── guides/
    └── mrdocs.yml
```

## 2. Design Rationale — Problems Solved

| Category | Component | Concrete Problem Solved |
|---|---|---|
| Memory | `slab_allocator`, `ebr`, `hazard_ptr` | Eliminates global `malloc` bottlenecks on coroutine frames under 32+ threads and solves lock-free queue node reclamation/ABA hazards. |
| Parking | `detail_eventcount` | Bridges lock-free queues and OS sleep (`std::atomic::wait`) with zero lost wakeups and no mutex on the fast path. |
| Serialization | `exec/strand` | Runs stateful workloads sequentially across a work-stealing pool without blocking mutexes across `co_await`. |
| Low-Contention | `seqlock`, `sharded_counter`, `single_flight`, `spinlock` | Eliminates cache-line bouncing on counters, gives lock-free reads for snapshots, and collapses thundering-herd duplicate requests. |
| Context & Safety | `task_context`, `inplace_stop_source`, `thread_cancellation_shield`, `async_drop` | Propagates deadlines/allocators/trace IDs across thread hops with zero allocations on scopes and prevents shutdown from aborting critical rollbacks. |
| I/O Completeness | `buffer`, `dns`, `ipc`, `process`, `mthread.sim.io` | Supports registered zero-copy `io_uring` buffer pools, non-blocking DNS/IPC/subprocesses, runtime `epoll` fallback, and deterministic network simulation. |
| Verification & DX | `specs/` (TLA+), `tests/model_check/` (GenMC), `tools/` | Exhaustively checks weak-memory atomics beyond TSan and exposes suspended coroutine chains in GDB/LLDB/Natvis. |

## 3. Architectural Micro-Details

### A. Dotted Sub-Modules & `import std;` Architecture
- **Named Sub-Modules Over Monolithic Partitions**: Each subsystem is an independent named module (`mthread.core`, `mthread.diag`, `mthread.memory`, `mthread.sync`, `mthread.exec`, `mthread.coro`, `mthread.sim`, `mthread.io`, `mthread.sim.io`, `mthread.par`) backed by its own CMake library target (`mthread::core`, etc.). An umbrella `export module mthread;` (`mthread::mthread`) re-exports enabled sub-modules.
- **Transitive Core Visibility**: Every sub-module above `mthread.core` does `export import mthread.core;` so consumers importing only `mthread.exec` can use `result<T>`, `error`, `inplace_stop_token`, `clock_source`, and `MTHREAD_ASSERT(...)` immediately.
- **Strict `import std;` & GMF Quarantine**: Public `.cppm` interfaces import `std` (never `std.compat` or C/OS headers). `.cppm` GMFs (`module;`) may `#include <mthread/macros.hpp>` only because `macros.hpp` contains zero standard or OS headers. OS headers live strictly inside `.cpp` GMFs (`detail_arch.cpp`, `detail_affinity.cpp`, `io/backend/*.cpp`).
- **Explicit `inline` Rule**: In C++23 module interfaces, member functions defined inside a class body are not implicitly `inline`. Hot non-template fast-path methods (`spinlock::lock()`, `eventcount::notify_one()`, `task_budget::consume()`) must carry explicit `inline`.

### B. Work-Stealing Scheduler & Worker Parking
- **LIFO Fast-Slot + Chase-Lev Deque**: Single-element per-worker LIFO fast-slot capped at 3 consecutive hops to preserve L1 cache locality without starving local deque items.
- **Fixed-Size Task Wrapper**: Internal cache-aligned `detail::unique_task<64>` guarantees deterministic 64-byte inline SBO regardless of `std::move_only_function` library support.
- **Sharded Priority Injection + 3-Stage Parking**: 3 priority lanes (`high`, `normal`, `background`) polled every 61st tick; `xoshiro128++` randomized steal victims; 32 pause spins → 4 yields → `eventcount::key` + `std::atomic::wait` sleep.

### C. Coroutines, Cancellation & Error Model
- **Symmetric Transfer & Slab Frames**: `task<T>::final_suspend` returns `std::coroutine_handle<>`; `operator new`/`delete` use `memory::slab_allocator` (`64B`–`1KB`) with lock-free MPSC remote-free inboxes.
- **Value-Type Error & `-fno-exceptions` Parity**: `mthread::error` is an 8-byte trivially copyable `(domain, code)` pair avoiding `std::error_category` cross-DSO identity issues. `task<result<T>>::await_transform` short-circuits `result<U>` / `.or_bail()` cleanly with zero exceptions.
- **Zero-Alloc `inplace_stop_source` & `task_context`**: Intrusive P2300-style stop source replaces heap-allocated `std::stop_source`, bridged to `std::stop_token` only at `std::jthread` boundaries.

### D. Completion I/O & Simulation Inversion
- `clock_source` and `clock_source_base` live in `mthread.core` using a non-virtual ops table so implementations work identically across `-fno-rtti` libraries and RTTI-enabled consumers.
- `mthread.io:driver` exports pure-C++23 `io_backend` and `io_op_base`; OS backends (`linux_uring.cpp`, `linux_epoll.cpp`, `bsd_kqueue.cpp`, `win_iocp.cpp`) are `PRIVATE` `.cpp` units, with runtime `ENOSYS`/`EPERM` fallback from `io_uring` to `epoll`.
- `mthread.sim.io` plugs `sim_io_backend` + `virtual_clock` into `io_context` so real `tcp_stream`, `timer`, and echo code run unchanged under fault injection.

### E. Cache-Line Discipline & Three-Tier Verification
- `cache_aligned<T>` uses explicit `64B` (`128B` on Apple Silicon) alignment for cross-ABI stability.
- Verified across: (1) compile-time `static_assert` offset tests (`test_layout.cpp`) + `scripts/check_cache_lines.py`, (2) GenMC model checks (`tests/model_check/`) + TLA+ specs (`specs/`), (3) deterministic `tests/sim/` `--seed` sweeps, and (4) ASan/UBSan/TSan hardware runs.
