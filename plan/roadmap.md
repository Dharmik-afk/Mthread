# Mthread Release Roadmap (`v0.0.1` to `v1.0.0`)

Single authoritative source for Mthread's versioning policy, API conventions, planned feature contracts, cross-cutting design decisions, milestone exit gates, and mandatory promotion gates.

- For the visual dependency-ordered timeline and status tracker, see [README.md](README.md).
- For the repository tree, subsystem rationale, and runtime invariants, see [architecture.md](architecture.md).
- For CMake 4.5+, toolchain probes, testing, and verification commands, see [implementation-guide.md](implementation-guide.md).

## Versioning & Release Policy

Effective after `v0.1.1`:

- **`VERSION` file:** Always strict `MAJOR.MINOR.PATCH` (enforced by [CMakeLists.txt](../CMakeLists.txt)). Never append `-alpha`, `-beta`, or `-rc` to `VERSION`.
- **Pre-`1.0.0` (`0.MINOR.PATCH`):**
  - **`0.MINOR.0`** — Cohesive feature wave or new subsystem. Intentional pre-1.0 breaking changes are allowed **only** on `MINOR` bumps and must include a `### Upgrading from <prev>` section in [CHANGELOG.md](../CHANGELOG.md).
  - **`0.MINOR.PATCH` (`PATCH >= 1`)** — Strictly reserved for bugfixes, documentation, build/CI fixes, and non-breaking internal refinements.
  - **Incremental checkpoints inside a minor** — Tagged as git prereleases (e.g., `v0.5.0-alpha.1`, `v0.5.0-beta.1`, `v0.9.0-rc.1`) rather than skipping patch numbers.
- **Post-`1.0.0` (`MAJOR.MINOR.PATCH`):** Standard SemVer 2.0.0 (breaking changes require `MAJOR`, additive features require `MINOR`, bugfixes require `PATCH`).
- **Historical baseline:** `v0.0.1`, `v0.0.2-alpha`, `v0.1.0`, and `v0.1.1` predate this policy and remain immutable in git tags and [CHANGELOG.md](../CHANGELOG.md).

## API Conventions (Baseline: `v0.1.1`)

All planned public APIs follow these five conventions until frozen at `v0.9.0-rc.1`:

1. **Construction:** Direct construction when valid-by-default; `T::create(...) -> result<T>` when runtime input, allocation, or OS setup can fail. No `make_*` factories.
2. **Verbs:** `verb(..., stop_token = {})` waits without limit; `verb_in(deadline, ..., stop_token = {})` is bounded (`deadline` first); `try_verb(...)` never blocks (`std::optional<guard>` on non-closeable lock/limit guards; `result<...>` with `errc::would_block` vs. `errc::closed` on closeable channels). Completion wins over cancellation; cancellation beats timeout.
3. **Errors:** Fallible operations return `result<T>` (`std::expected<T, error>`). No required exceptions and no `bool` timeout results. New subsystem error codes extend 1-byte `errc` additively.
4. **Ownership:** Move-only handles, non-`const` mutating methods, RAII guards, single-consume results. Moved-from misuse terminates via always-on `MTHREAD_REQUIRE`.
5. **Coroutines:** Same verb names and argument order as blocking equivalents, invoked with `co_await` (`MTHREAD_CO_TRY` / `MTHREAD_CO_TRY_VOID` ship in [macros.hpp](../include/mthread/macros.hpp)).

## Additive `errc` Evolution (`mthread.core:result`)

`mthread::errc` is backed by `std::uint8_t` (7 values in `v0.1.1`: `ok`, `timed_out`, `cancelled`, `closed`, `invalid_argument`, `misuse`, `resource_exhausted`). Planned additions keep `sizeof(error) == 1` and preserve exception-free `std::formatter<errc>` / `std::formatter<error>`:

| Target Version | Checkpoint | Proposed `errc` Additions | Primary Consumers |
| :--- | :--- | :--- | :--- |
| `v0.3.0` | `v0.3.0-beta.1` | `would_block` *(decided — #2)* | `spsc_sender::try_put`, `spsc_receiver::try_get`, `oneshot_sender::try_put`, `oneshot_receiver::try_get` |
| `v0.6.0` | `v0.6.0-alpha.2` | `io_error`, `connection_refused`, `connection_reset`, `broken_pipe`, `address_in_use`, `dns_failed` | `mthread.io:{tcp,udp,dns,signal}`, `mthread.sim.io` |
| `v0.6.0` | `v0.6.0-beta.1` | `not_found`, `permission_denied`, `already_exists`, `process_failed` | `mthread.io:{file,ipc,process}` |

## Planned CMake Feature Options

Existing options in [FeatureOptions.cmake](../cmake/FeatureOptions.cmake): `MTHREAD_NO_EXCEPTIONS`, `MTHREAD_ENABLE_IO`, `MTHREAD_ENABLE_DIAG`, `MTHREAD_BUILD_TESTS`, `MTHREAD_BUILD_EXAMPLES`, `MTHREAD_BUILD_BENCHMARKS`, `MTHREAD_INSTALL`, `MTHREAD_WERROR`.

| Option | Target Version | Controls |
| :--- | :--- | :--- |
| `MTHREAD_ENABLE_MEMORY` | `v0.3.0` | `mthread.memory` (`MTHREAD_MEMORY_API`) |
| `MTHREAD_ENABLE_SIM` | `v0.4.0` | `mthread.sim` (`MTHREAD_SIM_API`) |
| `MTHREAD_ENABLE_CORO` | `v0.5.0` | `mthread.coro` (`MTHREAD_CORO_API`) |
| `MTHREAD_ENABLE_IO` *(exists)* | `v0.6.0` | `mthread.io` (`MTHREAD_IO_API`) and `mthread.sim.io` (`MTHREAD_SIM_IO_API`) |
| `MTHREAD_ENABLE_PAR` | `v0.7.0` | `mthread.par` (`MTHREAD_PAR_API`) |

Visibility macros for every planned sub-module already exist in [macros.hpp](../include/mthread/macros.hpp).

## Cross-Cutting Design Decisions

### Resolved Decisions

| # | Target Version | Decision | Resolution |
| :--- | :--- | :--- | :--- |
| 1 | `v0.2.0` | `deadline` argument placement on payload verbs (`put_in`, `read_in`, `write_in`, `send_in`) | **Decided:** Standardize `deadline`-first everywhere; rename `v0.1.1` `queue<T>::put_in(value, d, tok)` to `put_in(d, value, tok)` in `v0.2.0` so `v0.3.0`–`v0.9.0` stay strictly additive. |
| 2 | `v0.3.0` | Error code returned by non-blocking `try_put` / `try_get` when full or empty | **Decided:** Add `errc::would_block` in `v0.3.0` alongside its first consumers (distinguishing full/empty from `errc::closed` and `errc::timed_out`). |
| 3 | `v0.3.0` | Channel handle topology for `spsc_queue<T>`, `oneshot<T>`, `watch<T>` | **Decided:** Split into move-only `(sender, receiver)` pairs returned by `T::create(...)`; dropping either half closes the channel. |
| 8 | `v0.2.0` | `mthread.diag:stacktrace` backend when `std::stacktrace` is unavailable | **Decided:** **(b)** Optional platform unwind inside GMF-quarantined `diag/stacktrace.cpp`, with **(a)** empty stub fallback when unavailable/disabled. Use `_Unwind_Backtrace` (`<unwind.h>`) + `dladdr()` (`<dlfcn.h>`) on Android API 24+/Linux/macOS (avoiding `<execinfo.h>`, which Bionic added in API 33) with raw hex PC fallback, and `CaptureStackBackTrace` on Windows. Probe `MTHREAD_HAS_UNWIND_BACKTRACE` in `cmake/PlatformBackends.cmake` and expose `stacktrace::is_supported()`. Under `MTHREAD_NO_EXCEPTIONS=ON`, pass `-funwind-tables` only when `MTHREAD_HAS_UNWIND_BACKTRACE == 1` so `capture()` still yields frames. |

### Open Decisions

Resolve each open decision before starting its owning milestone:

| # | Target Version | Decision | Options |
| :--- | :--- | :--- | :--- |
| 4 | `v0.3.0` | `watch_receiver<T>::await_change` lost-update protection | **(a)** Explicit `std::uint64_t seen_version` parameter (shown below), or **(b)** per-subscriber handle cursor. |
| 5 | `v0.5.0` | Return shape of `when_all`, `when_any`, `then`, `transfer` | **(a)** Return lazy `co_task<...>` for coroutine composition, or **(b)** overload on input handle (`task<T>` -> `task<...>`, `co_task<T>` -> `co_task<...>`). |
| 6 | `v0.5.0` | `strand` construction | **(a)** `strand(worker_pool&)` / `strand::create(worker_pool&)`, or **(b)** `worker_pool::strand()` member factory. |
| 7 | `v0.6.0` | `io_driver` threading model & OS error preservation | **(a)** Thread-per-core driver vs. shared driver, and **(b)** pure `errc` vs. `errc` + optional OS error detail inside `mthread.io`. |
| 9 | `v0.3.0` | Visibility of `mthread.memory` (`slab`, `ebr`, `hazard_ptr`) | **(a)** Public module with stable API, or **(b)** internal detail module consumed only by `mthread.sync`/`mthread.exec` until `v0.9.0`. |

## Historical Milestones (`v0.0.1` – `v0.1.1`)

Full released change details live in [CHANGELOG.md](../CHANGELOG.md).

### `v0.0.1` — Bootstrap & `import std;` Proof-of-Life *(Completed — `5e0b651`)*
- Established root `VERSION`, CMake 4.5+ Ninja-only `FILE_SET CXX_MODULES` build, `cmake/` toolchain modules, macro-only `include/mthread/macros.hpp`, bootstrap `mthread.core` + umbrella `mthread`, Mtest smoke test, and `ci-matrix.yml` / `ci-sanitizers.yml`.

### `v0.0.2-alpha` — Initial Core Foundations Prerelease *(Superseded — `060eec0`)*
- Prototyped low-level core vocabulary types, layout audits, and compile-fail diagnostics; superseded by the `v0.1.0` public API rework.

### `v0.1.0` — Reworked Public API, Sync, Worker Pool & Examples *(Completed — `ab50cb2`)*
- Shipped reworked `mthread.core`, `mthread.sync`, `mthread.exec`, `mthread.diag:formatters`, umbrella `mthread`, and buildable `examples/01`–`04` with `-fno-exceptions -fno-rtti` parity.

### `v0.1.1` — Unified Public API *(Completed — `2232090`)*
- Unified the public surface around `deadline`, `stopwatch`, `guarded<T>`, `task_scope` / `scoped_task<R>` / `scope`, plain / `_in` / `try_hold` verbs, move-only handles, `MTHREAD_REQUIRE`, `errc::resource_exhausted`, GMF-quarantined `os_thread`, `mthread.core` error formatters, and `find_dependency(Threads)` packaging.
- Historical record: [archive/v0.1.1-api-update.md](archive/v0.1.1-api-update.md) and [CHANGELOG.md](../CHANGELOG.md). Tag `v0.1.1` points to `2232090` (code release commit `114b75d`).

## Planned Milestones (`v0.2.0` – `v1.0.0`)

All signatures below are proposals until implemented and frozen at `v0.9.0-rc.1`.

### `v0.2.0` — Wave 1A: Sync Extensions, Work-Stealing Pool & `put_in` Normalization *(Current)*
- **Depends On:** `v0.1.1`
- **API Impact:** Wave 1A breaking change — renames `queue<T>::put_in(value, d, tok)` to `put_in(d, value, tok)` (decision #1). Post-`v0.2.0-beta.1` API-ergonomics review items are deferred to `v0.3.0`.
- **Archive:** [archive/v0.2.0-release-summary.md](archive/v0.2.0-release-summary.md)
- **Checkpoints:** `v0.2.0-alpha.1` (sync extensions + `put_in` rename), `v0.2.0-beta.1` (work-stealing scheduler + affinity + `stacktrace`), `b62a68b` (private support module refactor), `v0.2.0` (release polish & archive).
- **Targets / Deliverables:**
  - `mthread.sync:{rw_lock,latch,barrier,sharded_counter}` (`MTHREAD_SYNC_API`)
  - `mthread.exec` internals: Chase-Lev work-stealing deque with 3-hop LIFO fast-slot, sharded priority injection lanes with aging, 3-stage spin/yield/park via `eventcount`, randomized `xoshiro128++` victim selection, and `os/affinity.cpp` (`sched_setaffinity(gettid())` on Android, `pthread_setaffinity_np` on Linux, `SetThreadGroupAffinity` on Windows, optional `libnuma`)
  - `mthread.diag:stacktrace` + `diag/stacktrace.cpp` (`MTHREAD_DIAG_API`, using `std::stacktrace` when `MTHREAD_HAS_STD_STACKTRACE == 1`, platform unwind via `MTHREAD_HAS_UNWIND_BACKTRACE` otherwise, and empty stub fallback; exposes `stacktrace::is_supported()`)
  - Shared header-only/macro-guarded atomic state-machine harnesses for Chase-Lev deque and `eventcount` compiled by both `mthread.exec` and GenMC litmus tests
  - `benchmarks/bench_pool_scaling.cpp`, `specs/chase_lev_deque.tla`, `specs/eventcount.tla`
- **Proposed Public API:**
  ```cpp
  // mthread.sync:rw_lock
  class rw_lock {
  public:
      MTHREAD_SYNC_API rw_lock();
      rw_lock(rw_lock&&) noexcept;
      rw_lock& operator=(rw_lock&&) noexcept;
      // Exclusive
      [[nodiscard]] MTHREAD_SYNC_API write_guard hold();
      [[nodiscard]] result<write_guard> hold(const stop_token& tok);
      [[nodiscard]] MTHREAD_SYNC_API result<write_guard> hold_in(deadline d, const stop_token& tok = {});
      [[nodiscard]] MTHREAD_SYNC_API std::optional<write_guard> try_hold();
      // Shared
      [[nodiscard]] MTHREAD_SYNC_API read_guard hold_shared();
      [[nodiscard]] result<read_guard> hold_shared(const stop_token& tok);
      [[nodiscard]] MTHREAD_SYNC_API result<read_guard> hold_shared_in(deadline d, const stop_token& tok = {});
      [[nodiscard]] MTHREAD_SYNC_API std::optional<read_guard> try_hold_shared();
  };

  // mthread.sync:latch
  class latch {
  public:
      [[nodiscard]] static MTHREAD_SYNC_API result<latch> create(std::ptrdiff_t expected);
      MTHREAD_SYNC_API void count_down(std::ptrdiff_t n = 1) noexcept;
      [[nodiscard]] result<void> await(const stop_token& tok = {});
      [[nodiscard]] MTHREAD_SYNC_API result<void> await_in(deadline d, const stop_token& tok = {});
  };

  // mthread.sync:barrier
  class barrier {
  public:
      [[nodiscard]] static MTHREAD_SYNC_API result<barrier> create(std::ptrdiff_t expected);
      [[nodiscard]] result<void> arrive_and_await(const stop_token& tok = {});
      [[nodiscard]] MTHREAD_SYNC_API result<void> arrive_and_await_in(deadline d, const stop_token& tok = {});
  };

  // mthread.sync:sharded_counter
  class sharded_counter {
  public:
      MTHREAD_SYNC_API sharded_counter();
      MTHREAD_SYNC_API void add(std::int64_t delta = 1) noexcept;
      [[nodiscard]] MTHREAD_SYNC_API std::int64_t load() const noexcept;
  };
  ```
- **Constraints:**
  - Pimpl states for new sync primitives in `sync.cpp`; `rw_lock` is **writer-preferring** and matches `lock` strictly on self-re-entry (tracks both writer and reader owners; `MTHREAD_REQUIRE` on `hold()` / `hold_shared()` self-re-entry, `errc::misuse` on `hold(tok)` / `hold_in()` / `hold_shared(tok)` / `hold_shared_in()`, `std::nullopt` on `try_hold()` / `try_hold_shared()` when blocked).
  - `cache_aligned` shards verified by `scripts/check_cache_lines.py` and `test_layout.cpp` (128B on Apple Silicon, 64B elsewhere).
  - Chase-Lev `pop()` places `std::atomic_thread_fence(std::memory_order::seq_cst)` between the relaxed `bottom` decrement and `top` load (Lê et al. 2013) for ARM64 correctness.
  - Cap consecutive 3-hop LIFO fast-slot pops at 3; keep `eventcount` timed park respecting the `<= 24h` `wait_until` slice cap for Android Bionic `pthread_cond_timedwait`.
  - `<sched.h>`, `<pthread.h>`, `<windows.h>`, and `<numa.h>` confined to `os/affinity.cpp` GMF; on Android use `sched_setaffinity(gettid(), ...)` and treat `EPERM`/`EINVAL` (cgroups/SELinux/big.LITTLE hotplug) as best-effort degradation rather than failing `worker_pool::create()`.
  - `<unwind.h>`, `<dlfcn.h>`, and `<windows.h>` confined to `diag/stacktrace.cpp` GMF (decision #8): probe `MTHREAD_HAS_UNWIND_BACKTRACE` in `cmake/PlatformBackends.cmake`, use `_Unwind_Backtrace` + `dladdr()` (not `<execinfo.h>`) with hex PC fallback on POSIX/Android API 24+/macOS and `CaptureStackBackTrace` on Windows, expose `stacktrace::is_supported()`, and add `-funwind-tables` only when `MTHREAD_HAS_UNWIND_BACKTRACE == 1` under `MTHREAD_NO_EXCEPTIONS=ON`.
  - Because GenMC does not consume C++23 `import std;` modules directly, compile the same isolated Chase-Lev deque and `eventcount` atomic state-machine harnesses from both `mthread.exec` and GenMC litmus tests (no separate drifting copy).
- **Exit Gate:** TLA+ proofs (`chase_lev_deque.tla`, `eventcount.tla`) and GenMC weak-memory checks pass against the shared harnesses; zero thread leaks under ASan/TSan across `close()`/`stop()`/RAII drop; `queue::put_in(d, value, tok)` updates pass across unit tests, `examples/04_producer_consumer_queue.cpp`, `tests/unit/test_no_except_parity.cpp`, and `tests/compile_fail/compile_fail_cases.cpp` alongside the `CHANGELOG.md` upgrade note; `test_no_except_parity.cpp` verifies `stacktrace::capture()` is exception-free and safe.

### `v0.3.0` — Wave 1B: Memory Reclamation & Lock-Free Channels (`mthread.memory`, `mthread.sync`)
- **Depends On:** `v0.2.0`
- **API Impact:** Additive (`errc::would_block`, new modules/partitions, and ergonomic helpers), plus the deferred `v0.2.0` API-ergonomics review items below (to be resolved before implementation).
- **Deferred API Ergonomics Review (from `v0.2.0`):**
  1. **Release targeting & alias policy:** Confirm which renames land in `v0.3.0` and hard rename vs. temporary `[[deprecated]]` forwarders.
  2. **OS-thread naming:** Rename `mthread::run` → `mthread::spawn` and `mthread::scope` → `mthread::thread_scope` (keeping `pool.run` / `pool.scope`), or rename only `mthread::run`.
  3. **`pool.scope()` from a worker thread:** Keep `errc::misuse` + add `pool.in_worker()` (**Option A**), or add bounded cooperative same-scope helping for lock-free recursive fork-join (**Option B**).
  4. **Pool shutdown verbs:** Rename `close()` → `drain()` + make `stop()` return `[[nodiscard]] result<void>` (plus optional `request_stop()`) (**Option A**), or keep `close()`/`stop()` with symmetric `[[nodiscard]] result<void>` + docs (**Option B**).
  5. **Minor API preferences:** Keep `stop_token::sleep(deadline) -> bool`; rename `latch::try_await()` → `latch::is_ready()`; templatize `deadline::remaining<Dur = duration>()` (with or without `remaining_ms()`/`remaining_ns()`); add `MTHREAD_REQUIRE(code != errc::ok)` in `fail(errc)`.
  - Additive helpers queued alongside these decisions: `cache_aligned<T>` `operator->`/`operator*`/`get()`, `stop_source::link`, `stop_token::on_request_weak`, and `notify_on_stop`.
- **Checkpoints:** `v0.3.0-alpha.1` (`slab`, `ebr`, `hazard_ptr`), `v0.3.0-beta.1` (`errc::would_block`, `spsc_queue`, `oneshot`, `watch`).
- **Targets / Deliverables:**
  - `mthread.core:result`: add `errc::would_block` (decision #2)
  - `mthread.memory:{slab,ebr,hazard_ptr}` (`MTHREAD_MEMORY_API`, gated by `MTHREAD_ENABLE_MEMORY`): 64B–1024B thread-local slab arenas with lock-free MPSC remote-free inboxes, Epoch-Based Reclamation, and bounded-memory hazard pointers (visibility per decision #9)
  - `mthread.sync:{spsc_queue,oneshot,watch}` (`MTHREAD_SYNC_API`): split move-only `(sender, receiver)` pairs (decision #3); `mthread::queue<T>` remains the sole public MPMC queue name
- **Proposed Public API:**
  ```cpp
  // mthread.memory:hazard_ptr
  class hazard_domain {
  public:
      hazard_domain();
      template <typename T>
      [[nodiscard]] hazard_guard<T> protect(const std::atomic<T*>& slot) noexcept;
      template <typename T>
      void retire(T* ptr, void (*deleter)(T*) noexcept) noexcept;
  };

  // mthread.sync:spsc_queue<T>
  template <typename T>
  class spsc_sender {
  public:
      [[nodiscard]] result<void> put(T&& value, const stop_token& tok = {});
      [[nodiscard]] result<void> put_in(deadline d, T&& value, const stop_token& tok = {});
      [[nodiscard]] result<void> try_put(T&& value); // errc::would_block if full, errc::closed if closed
      void close() noexcept;
      [[nodiscard]] bool closed() const noexcept;
  };

  template <typename T>
  class spsc_receiver {
  public:
      [[nodiscard]] result<T> get(const stop_token& tok = {});
      [[nodiscard]] result<T> get_in(deadline d, const stop_token& tok = {});
      [[nodiscard]] result<T> try_get(); // errc::would_block if empty, errc::closed if closed & drained
      void close() noexcept;
      [[nodiscard]] bool closed() const noexcept;
  };

  template <typename T>
  class spsc_queue {
  public:
      [[nodiscard]] static result<std::pair<spsc_sender<T>, spsc_receiver<T>>>
      create(std::size_t capacity);
  };

  // mthread.sync:oneshot<T>
  template <typename T>
  class oneshot_sender {
  public:
      [[nodiscard]] result<void> put(T&& value, const stop_token& tok = {});
      [[nodiscard]] result<void> put_in(deadline d, T&& value, const stop_token& tok = {});
      [[nodiscard]] result<void> try_put(T&& value); // errc::would_block if filled, errc::closed if closed
      void close() noexcept;
      [[nodiscard]] bool closed() const noexcept;
  };

  template <typename T>
  class oneshot_receiver {
  public:
      [[nodiscard]] result<T> get(const stop_token& tok = {});
      [[nodiscard]] result<T> get_in(deadline d, const stop_token& tok = {});
      [[nodiscard]] result<T> try_get(); // errc::would_block if pending, errc::closed if closed
      void close() noexcept;
      [[nodiscard]] bool closed() const noexcept;
  };

  template <typename T>
  class oneshot {
  public:
      [[nodiscard]] static result<std::pair<oneshot_sender<T>, oneshot_receiver<T>>> create();
  };

  // mthread.sync:watch<T> (decision #4 covers await_change signature)
  template <typename T>
  class watch_sender {
  public:
      void store(T value);
      void close() noexcept;
      [[nodiscard]] bool closed() const noexcept;
  };

  template <typename T>
  class watch_receiver {
  public:
      [[nodiscard]] T load() const;
      [[nodiscard]] std::uint64_t version() const noexcept;
      [[nodiscard]] result<std::pair<T, std::uint64_t>> await_change(std::uint64_t seen_version,
                                                                     const stop_token& tok = {});
      [[nodiscard]] result<std::pair<T, std::uint64_t>> await_change_in(deadline d,
                                                                        std::uint64_t seen_version,
                                                                        const stop_token& tok = {});
      [[nodiscard]] bool closed() const noexcept;
  };

  template <typename T>
  class watch {
  public:
      [[nodiscard]] static result<std::pair<watch_sender<T>, watch_receiver<T>>> create(T initial);
  };
  ```
- **Constraints:** `slab`, `ebr`, and `hazard_ptr` support `-fno-exceptions -fno-rtti` with zero virtual calls across module boundaries; ring indices aligned to `cache_line_size`.
- **Exit Gate:** GenMC model checks verify lock-free channels; ABA stress tests and retired hazard-pointer node checks pass with zero leaks under ASan/LSan; `compile_fail` verifies non-copyable `(sender, receiver)` halves.

### `v0.4.0` — Wave 2: Deterministic Simulation Core & Fault Injection (`mthread.sim`)
- **Depends On:** `v0.2.0` *(can progress in parallel with `v0.3.0`)*
- **API Impact:** Additive.
- **Checkpoints:** `v0.4.0-alpha.1` (`scheduler`, `clock`), `v0.4.0-beta.1` (`faults`, `tests/sim/` CI sweep).
- **Targets / Deliverables:** `mthread.sim:{scheduler,clock,faults}` (`MTHREAD_SIM_API`, gated by `MTHREAD_ENABLE_SIM`), `tests/sim/` deterministic cancellation/race suites, and deterministic race examples.
- **Proposed Public API:**
  ```cpp
  // mthread.sim:clock
  class sim_clock {
  public:
      [[nodiscard]] time_point now() const noexcept;
      void advance(duration delta) noexcept;
  };

  // mthread.sim:scheduler
  class sim_scheduler {
  public:
      [[nodiscard]] static MTHREAD_SIM_API result<sim_scheduler> create(std::uint64_t seed);
      [[nodiscard]] result<void> run(fn::unique_fn<void() noexcept> fn);
      [[nodiscard]] bool step();
      [[nodiscard]] result<void> run_until_idle();
      [[nodiscard]] std::uint64_t seed() const noexcept;
      [[nodiscard]] sim_clock& clock() noexcept;
      [[nodiscard]] const std::vector<sim_trace_event>& trace() const noexcept;
  };
  ```
  - `fault_policy` configures deterministic delay ranges, drop probabilities, and injected `errc` codes and attaches directly to a `sim_scheduler` (or `sim_io_driver` in `v0.6.0`) with zero global state.
- **Constraints:** Zero hidden global RNG or wall-clock calls inside `mthread.sim`.
- **Exit Gate:** Identical 64-bit `--seed` produces bit-identical scheduling traces; 10,000 randomized cancellation and close schedules execute deterministically under 30 seconds in CI.

### `v0.5.0` — Wave 3: Coroutines, Async Sync, Strands & Combinators (`mthread.coro`)
- **Depends On:** `v0.3.0`, `v0.4.0`
- **API Impact:** Additive.
- **Checkpoints:** `v0.5.0-alpha.1` (`co_task`, `async_scope`, `sync_wait`, `stream`), `v0.5.0-alpha.2` (`async_lock`, `async_limit`, `async_event`, `strand`, cooperative budgeting), `v0.5.0-beta.1` (`combinators`).
- **Targets / Deliverables:** `mthread.coro:{co_task,async_scope,sync_wait,stream,async_lock,async_limit,async_event,strand,combinators}` (`MTHREAD_CORO_API`, gated by `MTHREAD_ENABLE_CORO`), `specs/async_scope_teardown.tla`, and `tests/sim/` cancellation/fairness suites.
- **Proposed Public API:**
  - Single coroutine task type `co_task<T>` (`co_await` consumes it and yields `result<T>`). Existing `mthread::task<T>` gains an awaiter adapter without adding a second coroutine task type.
  - `async_scope` mirrors `task_scope` (`run`, `token`, `cancel_all`) with structured `co_await` join on exit.
  - `sync_wait(co_task<T>, tok)` / `sync_wait_in(d, co_task<T>, tok)` bridge back to blocking callers.
  - `stream<T>` yields `co_await get(tok)` / `co_await get_in(d, tok)` and ends with `errc::closed`.
  - `async_lock` and `async_limit` (`async_limit(n)` / `create(n)`) offer `co_await hold(tok)`, `co_await hold_in(d, tok)`, `try_hold()` returning RAII guards; `async_event` offers `set`, `reset`, `is_set`, `co_await await(tok)`, `co_await await_in(d, tok)`.
  - `strand` *(construction per decision #6)* offers `run` and `post` matching `worker_pool`, plus `co_await` integration.
  - `when_all`, `when_any`, `then`, and `transfer` *(return shape per decision #5)* consume move-only handles, accept a trailing `stop_token = {}`, and yield `result<...>`.
- **Constraints:** Symmetric transfer prevents stack overflow; intrusive coroutine-frame waiter nodes avoid heap allocation during contended handoffs; zero `unhandled_exception()` throws under `MTHREAD_NO_EXCEPTIONS=1`.
- **Exit Gate:** `specs/async_scope_teardown.tla` verified; 100,000-deep immediately-ready `co_await` chain runs in constant stack space; zero heap allocations on contended async handoffs and composed pipelines (verified via overridden `operator new`); zero dangling-reference UB under ASan; deterministic `tests/sim/` fairness tests pass.

### `v0.6.0` — Wave 4: Timing Wheel, Async I/O, Networking, Files, IPC & Processes (`mthread.io`, `mthread.sim.io`)
- **Depends On:** `v0.4.0`, `v0.5.0`
- **API Impact:** Additive (new I/O and OS `errc` codes listed above).
- **Checkpoints:**
  - `v0.6.0-alpha.1` — `timer_wheel`, `buffer_pool`, `io_driver`, `linux_uring.cpp`, `linux_epoll.cpp`, `mthread.sim.io`, `benchmarks/bench_timers.cpp`
  - `v0.6.0-alpha.2` — `bsd_kqueue.cpp`, `win_iocp.cpp`, `tcp`, `udp`, `dns`, `signal`
  - `v0.6.0-beta.1` — `file`, `ipc`, `process`
- **Targets / Deliverables:** `mthread.io:{timer,buffer,driver,tcp,udp,dns,signal,file,ipc,process}` (`MTHREAD_IO_API`) and `mthread.sim.io` (`MTHREAD_SIM_IO_API`), both gated by `MTHREAD_ENABLE_IO=ON`.
- **Proposed Public API:**
  - `timer_wheel`: `schedule_after(duration, fn)` / `schedule_at(time_point, fn)` returning movable RAII `timer_handle` with `cancel()`.
  - `buffer_pool::create(count, bytes_per_buf)` leasing fixed byte spans (`std::span<std::byte>` / `std::span<const std::byte>`).
  - `io_driver::create(opts)` *(threading/error model per decision #7)*: `backend_name()`, `poll_in(d, tok)`, `wake()`, `close()`; mirrored by `sim_io_driver`.
  - `tcp_listener::create(endpoint)` -> `accept(tok)` / `accept_in(d, tok)`, `close()`; `tcp_stream::create(endpoint, tok)` / `create_in(d, endpoint, tok)` -> `read`/`read_in`, `write`/`write_in` (`deadline` first), `close()`.
  - `udp_socket::create(endpoint)` -> `send`/`send_in`, `receive`/`receive_in`, `close()`; `resolve(host, service, tok)` / `resolve_in(d, host, service, tok)`; `signal_waiter::create(signals)` -> `await(tok)` / `await_in(d, tok)`, `close()`.
  - `file::create(path, mode)` -> `read`/`read_in`, `write`/`write_in`, `close()`; `ipc_listener` / `ipc_stream` matching TCP naming (Unix domain sockets / Windows named pipes); `process::create(command, opts)` -> `await(tok)` / `await_in(d, tok)`, `terminate()`, `close()`, async stdio pipe handles.
- **Constraints:** Runtime fallback from `io_uring` to `epoll` on `ENOSYS`/`EPERM`; all OS headers (`<liburing.h>`, `<sys/epoll.h>`, `<sys/event.h>`, `<winsock2.h>`, `<netdb.h>`, `<signal.h>`) quarantined strictly inside `.cpp` GMFs.
- **Exit Gate:** `benchmarks/bench_timers.cpp` handles 1M active timers with sub-microsecond insert/cancel; zero ASan use-after-free on in-flight cancellation; identical TCP/UDP/timeout/signal/IPC/process suite passes on Linux (`io_uring` + `epoll`), macOS (`kqueue`), and Windows (`IOCP`) with zero zombie processes or leaked descriptors, plus `mthread.sim.io` fault-injection tests.

### `v0.7.0` — Wave 5: Data Parallelism & Task Dependency Graphs (`mthread.par`)
- **Depends On:** `v0.2.0` *(independent of `v0.4.0`–`v0.6.0`)*
- **API Impact:** Additive.
- **Targets / Deliverables:** `mthread.par:{partitioner,algorithms,mdspan,task_graph}` (`MTHREAD_PAR_API`, gated by `MTHREAD_ENABLE_PAR`).
- **Proposed Public API:**
  - Free functions `for_each`, `reduce`, `transform_reduce`, `scan`, and `sort` taking `(worker_pool&, range, ..., const stop_token& tok = {})` and returning `result<...>`.
  - `mdspan` overloads gated by `MTHREAD_HAS_STD_MDSPAN`.
  - `task_graph`: `add(fn) -> node_id`, `depends_on(node_id node, node_id dep)`, `run(worker_pool&, const stop_token& tok = {})`, `run_in(deadline d, worker_pool&, const stop_token& tok = {})`.
- **Exit Gate:** Near-linear scaling confirmed; dynamic DAGs propagate cancellation and errors cleanly; full `-fno-exceptions` parity verified.

### `v0.8.0` — Wave 6: Diagnostics, Fuzzing & Debugger Tooling
- **Depends On:** `v0.6.0`, `v0.7.0`
- **API Impact:** Additive.
- **Targets / Deliverables:** `mthread.diag:{deadlock,metrics}` (`MTHREAD_DIAG_API`), GDB/LLDB/Natvis debugger scripts, `tests/fuzz/` LibFuzzer targets, and `.github/workflows/ci-stress-nightly.yml`.
- **Proposed Public API:**
  - `deadlock_detector`: opt-in `snapshot() -> std::optional<deadlock_report>` exposing lock-wait cycle edges (zero cost when disabled).
  - `metrics_snapshot` / `pool_metrics(const worker_pool&)`: read-only structs with `std::formatter` specializations in `mthread.diag:formatters`.
- **Exit Gate:** Debugger scripts dump active tasks/pools cleanly; continuous LibFuzzer targets report zero crashes or hangs.

### `v0.9.0` — Wave 7: Release Candidate — API Freeze, Docs & Packaging
- **Depends On:** `v0.8.0`
- **API Impact:** Freeze at `v0.9.0-rc.1` (no breaking changes afterward).
- **Deliverables:** Public API audit across `mthread` and all dotted sub-modules against the 5 conventions above, installable `MthreadConfig.cmake`, `packaging/` (`conanfile.py`, `vcpkg/portfile.cmake`, `mthread.cps.in`), and `docs/`.
- **Exit Gate:** Downstream `find_package(Mthread CONFIG REQUIRED)` builds succeed across Linux, macOS, and Windows (static and `BUILD_SHARED_LIBS=ON`); public API frozen for 1.0.

### `v1.0.0` — Wave 8: General Availability & Stability Guarantee
- **Depends On:** `v0.9.0`
- **Deliverables:** Final RC bugfixes, signed release artifacts via `.github/workflows/release.yml`, updated `CHANGELOG.md`, `SECURITY.md`, and documented `1.x` SemVer and module-interface compatibility policy.
- **Exit Gate:** Zero open P0/P1 issues; 100% green matrix across CI sanitizers, GenMC model checks, ARM64/x86-64 stress suites, and deterministic sim sweeps.

---

## Mandatory Promotion Gates

| Gate | Active From | Tooling | What It Blocks |
| :--- | :--- | :--- | :--- |
| Module Hygiene | `v0.1.0` | CMake + Clang / GCC / MSVC | Any OS header leaking out of a Global Module Fragment, or internal details exposed as public API. |
| Memory & Thread Safety | `v0.1.0` | TSan, ASan, UBSan, LSan | Data races, coroutine use-after-free, unjoined threads, or leaked EBR/slab blocks. |
| Weak-Memory Correctness | `v0.2.0` | GenMC + ARM64 CI runners | Broken `memory_order_relaxed` / `acq_rel` assumptions that only fail on non-x86 hardware. |
| Exception-Free Parity | `v0.1.0` | Target-scoped `-fno-exceptions -fno-rtti` | Accidental `throw` or RTTI creeping into `std::expected` / `result<T>` code paths. |
| Cache-Line Discipline | `v0.1.0` | `test_layout.cpp` + `scripts/check_cache_lines.py` | Regressions placing two hot contended atomics on the same cache line. |
| Deterministic Replay | `v0.4.0` | `tests/sim/` `--seed` sweep | Non-determinism or flaky cancellation/shutdown ordering bugs. |
