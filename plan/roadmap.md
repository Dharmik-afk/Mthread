# Mthread Release Roadmap (`v0.0.1` to `v1.0.0`)

Mthread pairs an ergonomic, value-and-handle C++23 public API (`result<T>`, `deadline`, `stopwatch`, `stop_source`/`stop_token`, `run`/`task<T>`, `scope`, `worker_pool`, `lock`, `guarded<T>`, `limit`, `queue<T>`, `event`) with a strict modules-first (`import std;`), bottom-up verification-driven runtime. Pre-1.0, patch bumps (`0.x.y`) carry incremental milestones or fixes, while minor bumps (`0.x.0`) unlock major subsystems and public modules.

## Milestones

### `v0.0.1` — Bootstrap & `import std;` Proof-of-Life *(Completed Locally)*
- **Goal**: Prove C++23 module scanning and `import std;` end-to-end before writing concurrency code.
- **Deliverables**: Root `VERSION`, `CMakeLists.txt` (`CMAKE_CXX_STANDARD 23`, `CMAKE_CXX_SCAN_FOR_MODULES ON`, `FILE_SET CXX_MODULES`), `CMakePresets.json` (Ninja-only), `cmake/StdModuleConfig.cmake`, `cmake/CompilerWarnings.cmake`, `cmake/Sanitizers.cmake`, `cmake/FeatureOptions.cmake`, `cmake/PlatformBackends.cmake`, `include/mthread/macros.hpp`, bootstrap `mthread.core` + umbrella `mthread` modules, [Mtest](https://github.com/Dharmik-afk/Mtest.git) smoke test, and `ci-matrix.yml` / `ci-sanitizers.yml`.
- **Exit Gate**: Local `dev`, `release`, `asan`, `no-except`, `release-shared`, `clang-format`, and `clang-tidy` checks pass; GitHub Actions `ci-matrix.yml` and `ci-sanitizers.yml` pass across Linux, macOS, and Windows (`Clang 19.1+`, `GCC 15+` Linux / `16+` macOS, `MSVC 14.36+`).

### `v0.0.2-alpha` — Initial Core Foundations Prerelease *(Superseded by `v0.1.0`)*
- **Goal**: Prototype core vocabulary types (`error_domain`, `inplace_stop_source`, `clock_source`, `task_context`, `concepts`), layout audit, and compile-fail diagnostics before the ergonomic public API rework.

### `v0.1.0` — Reworked Public API, Sync Primitives, Worker Pool & Examples
- **Goal**: Ship the complete reworked public API across `mthread.core`, `mthread.sync`, `mthread.exec`, `mthread.diag`, umbrella `mthread`, and `examples/` with full `-fno-exceptions -fno-rtti` parity, move-only support, and race-free synchronization/pool internals.

### `v0.1.1` — Unified Public API (`deadline`, `guarded<T>`, `scope`, Move-Only Handles) *(Current)*
- **Goal**: Unify the `v0.1.0` surface around direct construction / `T::create()`, plain verbs + `_in(deadline, stop_token)` + `try_hold()`, move-only handles, non-`const` mutating methods, `guarded<T>`, structured `task_scope`, `MTHREAD_REQUIRE` contract enforcement, and GMF-quarantined OS thread launching (`pthread_create` / `_beginthreadex`) with `-fno-exceptions` `resource_exhausted` reporting.
- **Deliverables**:
  - `mthread.core`:
    - `:cache_line` (`cache_line_size`, `cache_aligned<T>`, `cpu_pause()`, `cpu_yield()`, `on_assert_fail()`, `detail_arch.cpp`)
    - `:time` (`clock = std::chrono::steady_clock`, `duration = std::chrono::nanoseconds`, `time_point`, count-up `stopwatch`, saturating `deadline`)
    - `:result` (1-byte trivially copyable lock-free `mthread::error` with `code()` & `operator==(error, errc)`, `errc::resource_exhausted`, `result<T>`, `ok`/`fail`, `std::formatter<errc/error>`, `MTHREAD_CO_TRY`/`MTHREAD_CO_TRY_VOID`, optional `#if !MTHREAD_NO_EXCEPTIONS` helpers)
    - `:unique_fn` (non-virtual RTTI-safe move-only 48B SBO callable wrapper `core::detail::unique_fn`)
    - `:stop` (`stop_source` with `request_stop() -> bool` & `stop_requested()`, `stop_token` with `sleep(deadline)`, `stop_hook`, `make_wakeup_hook`, `wait_until`)
  - `mthread.sync`:
    - `:lock` (move-only non-reentrant `lock` with `hold()`, `hold(tok)`, `hold_in(d, tok)`, `try_hold()` + RAII `lock_guard`)
    - `:guarded` (move-only `guarded<T>` with `with`, `with(tok, fn)`, `with_in(d, fn, tok)`, `load`, `store`)
    - `:limit` (move-only `limit(n)`, `limit::create(n)`, `hold*`, `try_hold()` + RAII `limit_guard`)
    - `:queue` (move-only `queue<T>(cap)`, `queue<T>::create(cap)`, `put`/`put_in` non-consuming on failure, `get`/`get_in`, `close`, `closed`, `size`, `capacity`)
    - `:event` (move-only `event`, `set`, `reset`, `is_set`, `await`, `await_in` returning `result<void>`)
  - `mthread.exec`:
    - `:task` (`task_state::{pending, running, completed, cancelled, failed}`, `is_final()`, move-only single-consume `task<T>`, immediate `pending` cancel on drop, `mthread::run` with `stop_token` injection, `result<U>` unwrapping, and `os_thread` GMF launcher)
    - `:scope` (`scoped_task<R>`, `task_scope`, `mthread::scope`)
    - `:worker_pool` (`pool_state`, `priority` with aging `100ms`/`250ms`, move-only `worker_pool`, `create`, `threads`, `run`, `run_after`, `run_at`, `run_every`, `post`, `scope`, `close`, `stop`)
  - `mthread.diag:formatters` (`std::formatter` for `version_info`, `time_point`, `stop_token`, `task_state`, `pool_state`, `priority`)
  - `include/mthread/macros.hpp` (`MTHREAD_REQUIRE` always-on assert hook alongside `MTHREAD_ASSERT`)
  - `examples/01`–`04`, `tests/unit/` (`test_death`, `test_update_example`, `test_bootstrap`, `test_layout`, `test_core`, `test_sync`, `test_exec`, `test_no_except_parity`), `tests/compile_fail/`, `scripts/check_cache_lines.py`.
- **Exit Gate**: All presets (`dev`, `release`, `asan`, `no-except`, `release-shared`, `no-diag`, and `tsan` in CI), `mthread.death.*`, `mthread.update_example`, all 4 examples, `cmake --install`, `scripts/check_cache_lines.py`, `clang-format --dry-run --Werror`, and `clang-tidy --warnings-as-errors='*'` pass cleanly.

### `v0.1.5` — Sync Extensions, Work-Stealing Pool, Eventcount & Thread Affinity
- **Goal**: Add extra sync primitives (`rw_lock`, `latch`, `barrier`, `sharded_counter`), `mthread.diag:stacktrace`, and upgrade `worker_pool` internals to a lock-free work-stealing scheduler without breaking the `v0.1.1` public API.
- **Pre-rewrite note**: Because `v0.1.1` reworked the public API right after `v0.1.0`, dogfood the current surface in a small real program and smooth out any API friction before rewriting scheduler internals.
- **Deliverables**: Chase-Lev work-stealing deque with 3-hop LIFO fast-slot, sharded priority injection lanes with aging, 3-stage spin/yield/park via `eventcount`, randomized `xoshiro128++` victim selection, `detail_affinity.cpp` (`sched_setaffinity(gettid())` on Android, `pthread_setaffinity_np` on Linux, `SetThreadGroupAffinity` on Windows, optional `libnuma`), `mthread.diag:stacktrace` (gated by `MTHREAD_HAS_STD_STACKTRACE`), and `benchmarks/bench_pool_scaling.cpp`.
- **Exit Gate**: TLA+ proofs (`specs/chase_lev_deque.tla`, `specs/eventcount.tla`) and GenMC weak-memory checks pass; zero thread leaks under ASan/TSan across `close()`/`stop()`/RAII drop.

### `v0.2.0` — Slab Allocator, EBR & Lock-Free Channels (`mthread.memory`, `mthread.sync`)
- **Goal**: Reduce allocator contention and provide high-throughput lock-free channels.
- **Deliverables**: `mthread.memory:slab` (64B–1024B thread-local arenas with lock-free MPSC remote-free inboxes), `mthread.memory:ebr` (Epoch-Based Reclamation), and lock-free `spsc` / `mpmc` / `oneshot` / `watch` channel flavors under `mthread.sync`.
- **Exit Gate**: GenMC verifies lock-free channels; ABA stress test passes with zero leaked nodes under ASan/LSan.

### `v0.2.5` — Hazard Pointers & Simulation Core (`mthread.memory`, `mthread.sim`)
- **Goal**: Land bounded-memory SMR and deterministic task interleaving *before* building coroutines and async I/O.
- **Deliverables**: `mthread.memory:hazard_ptr`, `mthread.sim:scheduler` (64-bit seeded PRNG interleaver + replayable trace), and `mthread.sim:clock` (virtual deterministic time).
- **Exit Gate**: Identical 64-bit `--seed` produces bit-identical task scheduling traces.

### `v0.3.0` — C++23 Coroutines & Structured Scopes (`mthread.coro`)
- **Goal**: Add C++23 `co_await` ergonomics seamlessly integrated with `mthread::task<T>`, `result<T>`, and `stop_token`.
- **Deliverables**: Symmetric-transfer coroutine support (`co_task<T>` / awaitable `task<T>`), `async_scope` (structured nursery with automatic cancellation & join-on-exit), `sync_wait`, `stream` (`async_generator<T>`), `specs/async_scope_teardown.tla`, and `tests/sim/` cancellation suites.
- **Exit Gate**: `specs/async_scope_teardown.tla` verified; 100,000-deep immediately-ready `co_await` chain runs in constant stack space; zero dangling-reference UB under ASan.

### `v0.3.5` — Async Synchronization, Strands & Cooperative Budgeting
- **Goal**: Provide non-blocking coroutine-friendly equivalents of `lock`, `limit`, and `event`, plus serialized `strand` execution.
- **Deliverables**: Intrusive zero-alloc `async_lock`, `async_limit`, `async_event`, `strand`, and cooperative preemption budgets.
- **Exit Gate**: Zero heap allocations during contended async handoffs; deterministic `tests/sim/` fairness tests pass.

### `v0.4.0` — Composable Async Combinators
- **Goal**: Provide allocation-free structured combinators bridging tasks, worker pools, and coroutines.
- **Deliverables**: `when_all`, `when_any`, `then`, and `transfer` integrated with `result<T>` and `stop_token` under full `-fno-exceptions` parity.
- **Exit Gate**: Zero heap allocations on composed pipelines; full `-fno-exceptions` parity verified.

### `v0.5.0` — Deterministic Simulation Fault Injection (`mthread.sim:faults`)
- **Goal**: Expand reproducible race and fault testing before OS networking.
- **Deliverables**: `mthread.sim:faults` (deterministic delay, drop, and error injection), expanded `tests/sim/` suites, and deterministic race examples.
- **Exit Gate**: 10,000 randomized cancellation and close schedules execute deterministically under 30 seconds in CI with bit-identical `--seed` replay.

### `v0.5.5` — Timing Wheel, Exported I/O Driver & Linux Proactor Core (`mthread.io`, `mthread.sim.io`)
- **Goal**: Land O(1) timer scheduling, pure-C++23 completion contracts, and the GMF-quarantined Linux I/O engine.
- **Deliverables**: `mthread.io:timer` (O(1) 4-level hierarchical timing wheel), `mthread.io:buffer` (vectored spans + registered fixed pools), `mthread.io:driver`, private OS backends `linux_uring.cpp` + `linux_epoll.cpp` (with runtime `ENOSYS`/`EPERM` fallback), and `mthread.sim.io` (when `MTHREAD_ENABLE_IO=ON`).
- **Exit Gate**: `benchmarks/bench_timers.cpp` handles 1M active timers with sub-microsecond insert/cancel; in-flight cancellation shows zero ASan use-after-free.

### `v0.6.0` — Cross-Platform Async Networking
- **Goal**: Bring parity to macOS/BSD and Windows and ship real network services.
- **Deliverables**: `bsd_kqueue.cpp`, `win_iocp.cpp`, `mthread.io:tcp`, `mthread.io:udp`, `mthread.io:dns`, `mthread.io:signal`, examples, and benchmarks.
- **Exit Gate**: Identical TCP/UDP/timeout/signal suite passes on Linux (`io_uring` + `epoll`), macOS (`kqueue`), and Windows (`IOCP`), plus fault-injection resilience tests under `mthread.sim.io`.

### `v0.6.5` — Async Files, IPC & Subprocesses
- **Goal**: Round out the systems-programming I/O surface.
- **Deliverables**: `mthread.io:file`, `mthread.io:ipc` (Unix domain sockets and Windows named pipes), and `mthread.io:process` (async child spawn, non-blocking stdio pipes, wait).
- **Exit Gate**: Cross-platform IPC and child-process stress tests pass with zero zombie processes or leaked descriptors.

### `v0.7.0` — Data Parallelism & Task Dependency Graphs (`mthread.par`)
- **Goal**: Add fork-join compute and DAG orchestration on `worker_pool`.
- **Deliverables**: `mthread.par:partitioner`, `mthread.par:algorithms` (`for_each`, `reduce`, `transform_reduce`, `scan`, `sort`), `mthread.par:mdspan` (gated by `MTHREAD_HAS_STD_MDSPAN`), and `mthread.par:task_graph`.
- **Exit Gate**: Near-linear scaling confirmed; dynamic DAGs propagate cancellation and errors cleanly.

### `v0.8.0` — Diagnostics, Fuzzing & Debugger Tooling
- **Goal**: Make production concurrency failures observable and debuggable.
- **Deliverables**: Debug-mode `mthread.diag:deadlock`, `mthread.diag:metrics`, GDB/LLDB/Natvis debugger scripts, `tests/fuzz/` LibFuzzer targets, and `.github/workflows/ci-stress-nightly.yml`.
- **Exit Gate**: Debugger scripts dump active tasks/pools cleanly; continuous fuzzing reports zero crashes or hangs.

### `v0.9.0` — Release Candidate: API Freeze, Docs & Packaging
- **Goal**: Lock public module interfaces, validate downstream consumption, and complete docs/packaging.
- **Deliverables**: Public API audit across `mthread` and all dotted sub-modules, installable `MthreadConfig.cmake`, `packaging/` (`conanfile.py`, `vcpkg/portfile.cmake`, `mthread.cps.in`), and `docs/`.
- **Exit Gate**: Downstream `find_package(Mthread CONFIG REQUIRED)` builds succeed across all three OSes (static and `BUILD_SHARED_LIBS=ON`); public API frozen for 1.0.

### `v1.0.0` — General Availability & Stability Guarantee
- **Goal**: Production release with SemVer and module-interface stability commitments.
- **Deliverables**: Final RC bugfixes, signed release artifacts via `.github/workflows/release.yml`, updated `CHANGELOG.md`, `SECURITY.md`, and documented `1.x` compatibility policy.
- **Exit Gate**: Zero open P0/P1 issues; 100% green matrix across CI sanitizers, GenMC model checks, ARM64/x86-64 stress suites, and deterministic sim sweeps.

---

## Mandatory Promotion Gates

| Gate | Active From | Tooling | What It Blocks |
|---|---|---|---|
| Module Hygiene | `v0.1.0` | CMake + Clang / GCC / MSVC | Any OS header leaking out of a Global Module Fragment, or internal details exposed as public API. |
| Memory & Thread Safety | `v0.1.0` | TSan, ASan, UBSan, LSan | Data races, coroutine use-after-free, unjoined threads, or leaked EBR/slab blocks. |
| Weak-Memory Correctness | `v0.1.5` | GenMC + ARM64 CI runners | Broken `memory_order_relaxed` / `acq_rel` assumptions that only fail on non-x86 hardware. |
| Exception-Free Parity | `v0.1.0` | Target-scoped `-fno-exceptions -fno-rtti` | Accidental `throw` or RTTI creeping into `std::expected` / `result<T>` code paths. |
| Cache-Line Discipline | `v0.1.0` | `test_layout.cpp` + `scripts/check_cache_lines.py` | Regressions placing two hot contended atomics on the same cache line. |
| Deterministic Replay | `v0.2.5` | `tests/sim/` `--seed` sweep | Non-determinism or flaky cancellation/shutdown ordering bugs. |
