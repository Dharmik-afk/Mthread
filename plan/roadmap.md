# Mthread Release Roadmap (`v0.0.1` to `v1.0.0`)

Mthread follows a strict bottom-up, verification-first progression: every layer locks in its memory-model proofs, sanitizers, and benchmarks before the next layer builds on top of it. Pre-1.0, patch bumps (`0.x.y`) carry incremental milestones or fixes, while minor bumps (`0.x.0`) unlock major subsystems and public modules.

## Milestones

### `v0.0.1` — Bootstrap & `import std;` Proof-of-Life *(Completed Locally)*
- **Goal**: Prove C++23 module scanning and `import std;` end-to-end before writing concurrency code.
- **Deliverables**: Root `VERSION`, `CMakeLists.txt` (`CMAKE_CXX_STANDARD 23`, `CMAKE_CXX_SCAN_FOR_MODULES ON`, `FILE_SET CXX_MODULES`), `CMakePresets.json` (Ninja-only), `cmake/StdModuleConfig.cmake`, `cmake/CompilerWarnings.cmake`, `cmake/Sanitizers.cmake`, `cmake/FeatureOptions.cmake`, `cmake/PlatformBackends.cmake`, `include/mthread/macros.hpp`, bootstrap `mthread.core` + umbrella `mthread` modules, [Mtest](https://github.com/Dharmik-afk/Mtest.git) smoke test, and `ci-matrix.yml` / `ci-sanitizers.yml`.
- **Exit Gate**: Local `dev`, `release`, `asan`, `no-except`, `release-shared`, `clang-format`, and `clang-tidy` checks pass; GitHub Actions `ci-matrix.yml` and `ci-sanitizers.yml` pass across Linux, macOS, and Windows (`Clang 19.1+`, `GCC 15+` Linux / `16+` macOS, `MSVC 14.36+`).

### `v0.0.2` — Core Foundations (`mthread.core`, `mthread.diag:formatters`) *(Completed Locally)*
- **Goal**: Establish zero-dependency vocabulary types, hardware layout discipline, and zero-allocation cancellation primitives.
- **Deliverables**:
  - `mthread.core:concepts` (`scheduler`, `sender`, `receiver`, `operation_state`, `awaitable`, `async_stream`, `stop_token_like`, and member-first P2300 CPOs)
  - `mthread.core:result` (8-byte trivially copyable lock-free `mthread::error`, `errc`, `error_domain`, `result<T> = std::expected<T, error>`, `from_errno`/`from_system`, non-aliasing `format_message`/`message`, `MTHREAD_CO_TRY_VOID`, and optional `#if !MTHREAD_NO_EXCEPTIONS` `error_exception`/`value_or_throw`/`error_from_current_exception`)
  - `mthread.core:stop_token` (zero-alloc `never_stop_token`, `inplace_stop_source`, `inplace_stop_token`, `inplace_stop_callback`, `stop_callback_for_t`, `linked_stop_source`, `std_stop_bridge`, plus `stop_token.cpp`)
  - `mthread.core:clock` (RTTI-safe non-virtual ops-table `clock_source`, `clock_source_base`, and `steady_clock()`)
  - `mthread.core:context` (`trace_id`, `span_id`, `task_context_settings`, immutable `task_context`, `thread_context_guard`, `thread_cancellation_shield`, plus `context.cpp`)
  - `mthread.core:cache_line` (`cache_aligned<T>`, `cpu_pause()`, `cpu_yield()`, `on_assert_fail()`), `mthread.core:intrusive` (`spin_backoff`, `intrusive_slist`, `intrusive_dlist`), `detail_arch.cpp` (x86 `_mm_pause` / ARM `yield`)
  - `mthread.diag:formatters` (`std::formatter` specializations) in `mthread.diag` (conditionally re-exported by umbrella `mthread` when `MTHREAD_ENABLE_DIAG=ON`)
  - `tests/unit/test_layout.cpp`, `tests/unit/test_core.cpp`, `tests/unit/test_no_except_parity.cpp` (zero-alloc parity), `scripts/check_cache_lines.py`, `.github/workflows/ci-layout-audit.yml`, and `tests/compile_fail/` misuse + concept diagnostics.
- **Exit Gate**: `scripts/check_cache_lines.py` wired into `ci-layout-audit.yml`; `test_layout.cpp` verifies offsets at compile time; `tests/compile_fail/` verifies misuse and concept error clarity; zero unintended heap allocations in `mthread.core`; local `dev`, `release`, `asan`, `no-except`, `release-shared`, `no-diag`, `cmake --install`, `clang-format`, and `clang-tidy` checks pass.

### `v0.0.3` — Sync Primitives & Stacktrace Seed (`mthread.sync` basics, `mthread.diag:stacktrace`)
- **Goal**: Ship thread-safe building blocks needed by the runtime itself.
- **Deliverables**: `synchronized<T>` / `rw_synchronized<T>` (Rust-style owning Mutex/RwLock guards), TTAS/MCS `spinlock` (`inline` fast paths), `seqlock`, `sharded_counter`, and `mthread.diag:stacktrace` (`std::stacktrace` capture gated by `MTHREAD_HAS_STD_STACKTRACE` probe).
- **Exit Gate**: Negative compile-fail tests prove `synchronized<T>` cannot be dereferenced without holding a lock guard; sanitizer stress tests pass on x86-64 and ARM64 runners.

### `v0.1.0` — Baseline Thread Pool & Blocking Separation (`mthread.exec` MVP)
- **Goal**: Get a clean, working RAII execution engine running to establish baseline performance numbers.
- **Deliverables**: `mthread.exec:scheduler` (`inline_scheduler`, `pool_scheduler`), mutex-backed `mthread.exec:thread_pool` built on `std::jthread` and internal `detail::unique_task<64>` (cache-aligned SBO; avoids `std::move_only_function` toolchain variance), elastic `blocking_pool` with idle thread reaping, configurable shutdown modes (`drain`, `cancel`, `abort`), and `examples/01_hello_mthread.cpp`.
- **Exit Gate**: Zero thread leaks under ASan/TSan across all shutdown modes; baseline `benchmarks/bench_pool_scaling.cpp` recorded as the target to beat in `v0.1.5`.

### `v0.1.5` — Work-Stealing, Eventcount & NUMA Affinity
- **Goal**: Replace the central mutex queue with a production lock-free scheduler.
- **Deliverables**: Chase-Lev work-stealing deque (`mthread.exec:deque`) with a Tokio-style LIFO fast-slot (capped at 3 hops), sharded priority injection lanes (`high`, `normal`, `background` polled every 61st tick), 3-stage spin/yield/park via `mthread.exec:eventcount`, randomized `xoshiro128++` victim selection, and `detail_affinity.cpp` (pinning via `sched_setaffinity(gettid())` on Android, `pthread_setaffinity_np` on Linux, `SetThreadGroupAffinity` on Windows, QoS, optional `libnuma`).
- **Exit Gate**: TLA+ proofs (`specs/chase_lev_deque.tla`, `specs/eventcount.tla`) pass TLC model checking; GenMC (`tests/model_check/`) proves zero weak-memory races and zero lost wakeups; nightly stress harness scales cleanly across cores.

### `v0.2.0` — Epoch-Based Reclamation & Lock-Free Channels (`mthread.memory:ebr`, `mthread.sync:channel`)
- **Goal**: Solve lock-free queue reclamation and ship high-throughput message passing.
- **Deliverables**: `mthread.memory:ebr` (Epoch-Based Reclamation with global epoch counter and thread-local retire lists) and all `mthread.sync` channel flavors: wait-free SPSC, bounded Vyukov MPMC, unbounded EBR-backed MPMC, `oneshot`, `broadcast`, and `watch`.
- **Exit Gate**: GenMC verifies `mc_oneshot.cpp` and SPSC; `benchmarks/bench_channels.cpp` profiled; ABA stress test passes with zero leaked nodes under ASan/LSan.

### `v0.2.5` — Slab Allocator, Hazard Pointers & Simulation Core (`mthread.memory`, `mthread.sim`)
- **Goal**: Eliminate coroutine heap contention and land deterministic task interleaving *before* building coroutines and async locks.
- **Deliverables**:
  - `mthread.memory:slab` (thread-local 64B–1024B size-classed arenas with lock-free MPSC remote-free inboxes), `mthread.memory:pmr`, `mthread.memory:hazard_ptr`, and `benchmarks/bench_slab_vs_malloc.cpp`.
  - Early `mthread.sim` core (independent of `mthread.io`): `sim_scheduler` (64-bit seeded PRNG interleaver + replayable trace), `virtual_clock` (implementing `mthread.core`'s `clock_source`).
- **Exit Gate**: `bench_slab_vs_malloc.cpp` shows tail-latency wins at 16+ threads; identical 64-bit `--seed` produces bit-identical task scheduling traces.

### `v0.3.0` — Coroutines & Structured Concurrency (`mthread.coro`)
- **Goal**: Deliver ergonomic, leak-proof C++23 async/await execution.
- **Deliverables**: Slab-allocated symmetric-transfer `task<T>` (with `await_transform` short-circuiting on `result<U>` / `.or_bail()` for native `-fno-exceptions` error propagation), `sync_wait`, `async_scope` (structured nursery with zero-alloc `inplace_stop_source`, fail-fast cancellation, and join-on-exit), `async_drop` (`uncancellable`, `co_finally`), `stream` (`async_generator<T>`), `specs/async_scope_teardown.tla`, `examples/02_structured_nursery.cpp`, and `tests/sim/` cancellation suites.
- **Exit Gate**: `specs/async_scope_teardown.tla` verified; 100,000-deep immediately-ready `co_await` chain runs in constant stack space; zero dangling-reference UB under ASan.

### `v0.3.5` — Async Synchronization, Strands & Budgeting
- **Goal**: Eliminate blocking OS locks inside coroutines and prevent noisy-neighbor task starvation.
- **Deliverables**: Zero-allocation intrusive `async_mutex`, `async_rwlock` (writer-fair), `async_cv`, `async_semaphore`, `latch_barrier`, `single_flight`, lock-free `mthread.exec:strand` serializer, and Tokio-style `mthread.exec:budget` cooperative preemption quotas (`inline` fast paths).
- **Exit Gate**: Zero heap allocations verified during contended lock handoffs; fairness and `tests/sim/` race tests confirm a hot yielding coroutine cannot starve sibling tasks.

### `v0.4.0` — Bounded P2300-Aligned Senders & Combinators
- **Goal**: Provide a zero-overhead, allocation-free structured async pipeline bridging coroutines and C++26 `std::execution`.
- **Deliverables**: Bounded P2300 subset in `mthread.exec:sender` and `mthread.exec:combinators`: `connect`/`start`, `set_value`/`set_error`/`set_stopped`, two environment queries (`get_scheduler`, `get_stop_token`), automatic `co_await` interop, and 7 core combinators (`just`, `then`, `let_value`, `when_all`, `when_any`, `transfer`, `bulk`).
- **Exit Gate**: Zero heap allocations on a 5-stage `then`/`when_all` pipeline; full `-fno-exceptions` parity across all combinators via `result<T>`.

### `v0.5.0` — Deterministic Simulation Fault Injection (`mthread.sim:faults`)
- **Goal**: Expand reproducible race and fault testing before OS networking.
- **Deliverables**: `mthread.sim:faults` (deterministic delay, drop, and error injection), expanded `tests/sim/` suites, and `examples/05_deterministic_race_test.cpp`.
- **Exit Gate**: 10,000 randomized cancellation and channel-close schedules execute deterministically under 30 seconds in CI with bit-identical `--seed` replay.

### `v0.5.5` — Timing Wheel, Exported I/O Driver & Linux Proactor Core (`mthread.io`, `mthread.sim.io`)
- **Goal**: Land O(1) timer scheduling, pure-C++23 completion contracts, and the GMF-quarantined Linux I/O engine.
- **Deliverables**: `mthread.io:timer` (O(1) 4-level hierarchical timing wheel using `clock_source`), `mthread.io:buffer` (registered fixed pools + lifetime-safe `buffer_slice`), exported `mthread.io:driver` (`io_backend`, `io_op_base`), private OS `.cpp` implementations `linux_uring.cpp` (SQPOLL, registered buffers, multishot accept/recv, `io_uring_prep_cancel` barrier) and `linux_epoll.cpp` (with runtime `ENOSYS`/`EPERM` fallback), plus thin `mthread.sim.io` (`sim_io_backend` built when `MTHREAD_ENABLE_IO=ON`).
- **Exit Gate**: `benchmarks/bench_timers.cpp` handles 1M active timers with sub-microsecond insert/cancel; cancelling in-flight `io_uring` operations shows zero ASan use-after-free.

### `v0.6.0` — Cross-Platform Async Networking
- **Goal**: Bring parity to macOS/BSD and Windows and ship real network services.
- **Deliverables**: `bsd_kqueue.cpp`, `win_iocp.cpp`, `mthread.io:tcp`, `mthread.io:udp` (batch `recvmmsg` where supported), `mthread.io:dns`, `mthread.io:signal`, `examples/03_async_http_echo.cpp`, and `benchmarks/bench_io_echo.cpp`.
- **Exit Gate**: Identical TCP/UDP/timeout/signal suite passes on Linux (`io_uring` + `epoll`), macOS (`kqueue`), and Windows (`IOCP`); real `tcp_stream` + `mthread.sim.io` fault-injection tests verify resilience against partial reads, `EAGAIN`, and mid-handshake cancellation.

### `v0.6.5` — Async Files, IPC & Subprocesses
- **Goal**: Round out the systems-programming I/O surface.
- **Deliverables**: `mthread.io:file` (`io_uring` + `blocking_pool` fallback), `mthread.io:ipc` (Unix domain sockets and Windows named pipes), and `mthread.io:process` (async child spawn, non-blocking stdio pipes, exit-status await).
- **Exit Gate**: Cross-platform IPC and child-process stress tests pass with zero zombie processes or leaked file descriptors.

### `v0.7.0` — Data Parallelism & Task Dependency Graphs (`mthread.par`)
- **Goal**: Add fork-join compute and DAG orchestration on the same work-stealing pool.
- **Deliverables**: `mthread.par:partitioner` (auto, static, affinity-guided), `mthread.par:algorithms` (`for_each`, `reduce`, `transform_reduce`, `scan`, `sort` over C++23 ranges), `mthread.par:mdspan` (tiled traversal over `std::mdspan` gated by `MTHREAD_HAS_STD_MDSPAN`), `mthread.par:task_graph` (static/dynamic DAGs, conditional nodes, subgraphs), and `examples/04_parallel_mdspan_pipeline.cpp`.
- **Exit Gate**: Near-linear scaling confirmed up to 32+ cores; dynamic DAG subgraphs propagate cancellation and errors without deadlocking workers.

### `v0.8.0` — Diagnostics, Fuzzing & Debugger Tooling
- **Goal**: Make production concurrency failures observable and debuggable.
- **Deliverables**: Debug-mode `mthread.diag:deadlock` (lock-order graph + worker stall watchdog), `mthread.diag:metrics` (sharded counters, latency histograms, OTel hook), async coroutine stacktrace reconstruction, `tools/gdb/mthread_printers.py`, `tools/lldb/mthread_formatters.py`, `tools/natvis/mthread.natvis`, `scripts/flamegraph.sh`, LibFuzzer targets (`tests/fuzz/`), and `.github/workflows/ci-stress-nightly.yml`.
- **Exit Gate**: GDB/LLDB scripts dump suspended `async_scope` trees in CI tests; continuous fuzzing reports zero crashes or hangs.

### `v0.9.0` — Release Candidate: API Freeze, Docs & Packaging
- **Goal**: Lock public module interfaces, validate downstream consumption, and complete docs/packaging.
- **Deliverables**: Public API audit across `mthread` and all dotted sub-modules, installable `MthreadConfig.cmake` with `FILE_SET CXX_MODULES`, `packaging/` (`conanfile.py`, `vcpkg/portfile.cmake`, `mthread.cps.in`), `docs/mrdocs.yml`, `docs/adr/`, `docs/guides/`, and comparative benchmarks.
- **Exit Gate**: Downstream `find_package(Mthread CONFIG REQUIRED)` builds succeed across all three OSes (both static and `BUILD_SHARED_LIBS=ON`); public API frozen for 1.0.

### `v1.0.0` — General Availability & Stability Guarantee
- **Goal**: Production release with SemVer and module-interface stability commitments.
- **Deliverables**: Final RC bugfixes, signed release artifacts via `.github/workflows/release.yml`, updated `CHANGELOG.md`, `SECURITY.md` disclosure process, and documented `1.x` compatibility policy.
- **Exit Gate**: Zero open P0/P1 issues; 100% green matrix across CI sanitizers, GenMC model checks, ARM64/x86-64 stress suites, and deterministic sim sweeps.

---

## Mandatory Promotion Gates (Every Version Tag from `v0.1.0`)

| Gate | Tooling | What It Blocks |
|---|---|---|
| Module Hygiene | CMake + Clang / GCC / MSVC | Any OS header leaking out of a Global Module Fragment, or internal details exposed as public API. |
| Memory & Thread Safety | TSan, ASan, UBSan, LSan | Data races, coroutine use-after-free, unjoined `std::jthread`, or leaked EBR/slab blocks. |
| Weak-Memory Correctness | GenMC + ARM64 CI runners | Broken `memory_order_relaxed` / `acq_rel` assumptions that only fail on non-x86 hardware. |
| Exception-Free Parity | Target-scoped `-fno-exceptions -fno-rtti` | Accidental `throw` or RTTI creeping into `std::expected` / `result<T>` code paths. |
| Cache-Line Discipline | `test_layout.cpp` + `scripts/check_cache_lines.py` | Regressions placing two hot contended atomics on the same cache line. |
| Deterministic Replay | `tests/sim/` `--seed` sweep | Non-determinism or flaky cancellation/shutdown ordering bugs. |
