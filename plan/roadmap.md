# Mthread Release Roadmap (`v0.0.1` to `v1.0.0`)

Single authoritative source for Mthread's versioning policy, API conventions, planned feature contracts, cross-cutting design decisions, milestone exit gates, and mandatory promotion gates.

- For the visual dependency-ordered timeline and status tracker, see [README.md](README.md).
- For the repository tree, subsystem rationale, and runtime invariants, see [architecture.md](architecture.md).
- For CMake 4.5+, toolchain probes, testing, and verification commands, see [implementation-guide.md](implementation-guide.md).
- For the optional runtime layer that grows across waves, see [`mthread.manager` Design Charter](#mthreadmanager-design-charter-decision-15) and [Manager Track at a Glance](#manager-track-at-a-glance).

## Versioning & Release Policy

Effective after `v0.1.1`:

- **`VERSION` file:** Always strict `MAJOR.MINOR.PATCH` (enforced by [CMakeLists.txt](../CMakeLists.txt)). Never append `-alpha`, `-beta`, or `-rc` to `VERSION`.
- **Pre-`1.0.0` (`0.MINOR.PATCH`):**
  - **`0.MINOR.0`** — Cohesive feature wave or new subsystem. Intentional pre-1.0 breaking changes are allowed **only** on `MINOR` bumps and must include a `### Upgrading from <prev>` section in [CHANGELOG.md](../CHANGELOG.md).
  - **`0.MINOR.PATCH` (`PATCH >= 1`)** — Strictly reserved for bugfixes, documentation, build/CI fixes, and non-breaking internal refinements.
  - **Incremental checkpoints inside a minor** — Tagged as git prereleases (e.g., `v0.7.0-alpha.1`, `v0.7.0-beta.1`, `v0.10.0-rc.1`) rather than skipping patch numbers.
- **Post-`1.0.0` (`MAJOR.MINOR.PATCH`):** Standard SemVer 2.0.0 (breaking changes require `MAJOR`, additive features require `MINOR`, bugfixes require `PATCH`).
- **Historical baseline:** `v0.0.1`, `v0.0.2-alpha`, `v0.1.0`, and `v0.1.1` predate this policy and remain immutable in git tags and [CHANGELOG.md](../CHANGELOG.md).

## API Conventions (Baseline: `v0.2.0`)

All planned public APIs follow these five conventions until frozen at `v0.10.0-rc.1`:

1. **Construction:** Direct construction when valid-by-default; `T::create(...) -> result<T>` when runtime input, allocation, or OS setup can fail. No `make_*` factories.
2. **Verbs:** `verb(..., stop_token = {})` waits without limit; `verb_in(deadline, ..., stop_token = {})` is bounded (`deadline` first); `try_verb(...)` never blocks and returns `result<...>` (`errc::would_block`, `errc::closed`, or `errc::misuse` starting in `v0.6.0`, unifying earlier `std::optional<guard>` splits — Decision #27). Completion wins over cancellation; cancellation beats timeout.
3. **Errors:** Fallible operations return `result<T>` (`std::expected<T, error>`). No required exceptions and no `bool` timeout results. New subsystem error codes extend 1-byte `errc` additively.
4. **Ownership:** Move-only handles doing one job well (`task<T>` for one-shot completion, `schedule_handle` for repeating schedules in `v0.6.0`), non-`const` mutating methods, RAII guards (`.unlock()` for locks, `.release()` for permits, `.reset()` for reclamation), and single-consume results. Moved-from misuse terminates via always-on `MTHREAD_REQUIRE`.
5. **Coroutines:** Same verb names and argument order as blocking equivalents, invoked with `co_await` (`MTHREAD_CO_TRY` / `MTHREAD_CO_TRY_VOID` ship in [macros.hpp](../include/mthread/macros.hpp)).

`mthread.manager` follows these five conventions **and** the Manager Design Charter below.

## `mthread.manager` Design Charter (Decision #15)

`mthread::manager` is an **optional policy layer over the public primitives** for the most common use case: "give me a sensible runtime and handle the threads for me." It is never required. Everything it does can be done by hand with the same public modules a user can already import.

### Charter Rules

1. **Optional leaf.** No other Mthread module imports `mthread.manager`. It is the topmost module (it imports public `core`, `sync`, `exec`, and later `sim`, `coro`, `io`, `par`, `diag`), gated by `MTHREAD_ENABLE_MANAGER`, and re-exported by the umbrella `mthread` only when enabled.
2. **Manual-Equivalence Rule.** Every capability the manager uses must be reachable by users through public API. `mthread.manager` imports **only public modules**: never the private support modules (`mthread.time`, `mthread.fn`, `mthread.wait`, `mthread.os`) and never private `mthread_exec` headers (`chase_lev.hpp`, `eventcount.hpp`). If the manager needs something that is not public yet, the primitive is made public first (additively), so users benefit too.
3. **Escape hatches, no manager-only types.** Accessors return the underlying public objects (`compute()`, `blocking()`, `token()`, later `io()` and `timers()`). Submission returns the same `task<T>`, `result<T>`, and guard types the raw primitives return. A user can take any object out of the manager and keep using it directly.
4. **Policy, not engine.** The manager decides *placement, priority, admission, tracking, and shutdown order at submit/teardown time*. It never runs its own queue, never creates scheduler threads of its own beyond the pools it owns, and never changes work-stealing, priority aging, or parking behavior inside `worker_pool`.
5. **Same verbs, same argument order.** Manager methods reuse `worker_pool` names (`run`, `run_after`, `run_at`, `run_every`, `post`, `scope`, `close`, `stop`) and the five API conventions (`_in` deadline-first, `try_` non-blocking, `result<T>` errors).
6. **Additive growth.** Each wave adds manager capabilities without changing earlier manager signatures. A default-constructed `manager` always keeps working; new options default to neutral/off; capabilities that compose an optional module compile only when that module's `MTHREAD_ENABLE_*` flag is on.
7. **Exception-free parity.** Every manager capability is covered by the `-fno-exceptions -fno-rtti` parity test.
8. **Parity proof per feature.** Each capability ships with (a) unit tests, (b) a **by-hand parity test** that reproduces the same behavior using only public primitives, and (c) a by-hand recipe in the documentation/examples. This is enforced by the **Manual Parity** promotion gate.

### Manager Track at a Glance

All signatures are proposals until implemented and frozen at `v0.10.0-rc.1`. A slice lands only when the public features it composes exist.

| Slice | Lands In | Manager Capability | Composes (public primitives) | By-Hand Equivalent |
| :--- | :--- | :--- | :--- | :--- |
| **M1** Core Runtime | `v0.3.0-beta.2` | Hardware-sized compute pool, forwarded `run`/`run_after`/`run_at`/`run_every`/`post`/`scope`, root `stop_token`, tracked submission with `in_flight()` / `wait_idle_in()`, `close()` / `stop()` / `shutdown_in(deadline)`, pool adoption | `worker_pool`, `stop_source::link`, `worker_pool::in_worker()`, `result<void> stop()` (decision #13), `guarded` / `sharded_counter` / `event`, `deadline` | Construct a `worker_pool` + `stop_source`; wrap submitted callables with a counter decrement; call `close()` then `stop()` on a timer |
| **M2** Blocking Pool, Topology & Admission | `v0.3.0-beta.3` | Optional blocking pool + `run_blocking`, topology policy (non-oversubscribing pools), per-class concurrency caps (`add_class`, `run`/`run_in`/`try_run` with a class), debug misuse guard | second `worker_pool`, `pool_options` / `affinity_policy`, `limit` / `limit_guard`, `errc::would_block` (beta.1), `in_worker()` | Two `worker_pool`s with disjoint `pool_options`; acquire a `limit_guard` before submit and move it into the task |
| **M3** Deterministic Runtime | `v0.4.0-beta.2` | `sim_manager` mirroring the manager's submit/track/shutdown surface on `sim_scheduler` (decision #17); shutdown-race sweeps | `mthread.sim:{scheduler,clock,faults}` | Drive `sim_scheduler` directly |
| **M4** Coroutine Runtime | `v0.5.0-beta.2` | `run(co_task<T>)` overload, `strand()` factory, `async_scope()`, root-token propagation into coroutine scopes, manager shutdown covered by `async_scope_teardown.tla` | `co_task`, `async_scope`, `strand`, `when_all` / `when_any` | Build `async_scope` / `strand` on `compute()` yourself |
| **M5** I/O Runtime | `v0.7.0-beta.2` | `io()` / `timers()` accessors, owned `io_driver` + `timer_wheel` (when `MTHREAD_ENABLE_IO=ON`), blocking-pool fallback for blocking file work, extended shutdown ordering | `io_driver`, `timer_wheel`, `file`, `tcp_listener` | `io_driver::create`, `timer_wheel`, close in reverse order |
| **M6** Parallel Defaults | `v0.8.0` | `for_each` / `reduce` / `transform_reduce` / `scan` / `sort` / `run_graph` sugar defaulting to `compute()` + root token | `mthread.par` free functions, `task_graph` | Call `par::*(pool, ...)` with your own pool/token |
| **M7** Observability | `v0.9.0` | `metrics()` composing per-pool `pool_metrics` plus in-flight and per-class counters; debugger-visible manager state; shutdown fuzz target | `pool_metrics`, `deadlock_detector`, `metrics_snapshot` | Call `pool_metrics(pool)` per pool |
| **M8** Optional State Slots | `v0.9.0` *(non-blocking for GA, see decision #20)* | Typed shared-state slots with directional handles and deadlock-free multi-slot locking | `rw_lock`, `lock`, `guarded<T>`, `sync::lock_all` (`v0.8.0`) | `guarded<T>` + `sync::lock_all` directly |
| **M9** Freeze | `v0.10.0-rc.1` | API audit against the five conventions and this Charter; manager cookbook where every recipe shows its by-hand equivalent | — | — |

```mermaid
flowchart LR
    M1["M1 Core Runtime\nv0.3.0-beta.2"] --> M2["M2 Blocking Pool,\nTopology & Admission\nv0.3.0-beta.3"]
    M1 --> M3["M3 sim_manager\nv0.4.0-beta.2"]
    M2 --> M4["M4 Coroutine Runtime\nv0.5.0-beta.2"]
    M3 --> M4
    M4 --> M5["M5 I/O Runtime\nv0.7.0-beta.2"]
    M2 --> M6["M6 Parallel Defaults\nv0.8.0"]
    M5 --> M7["M7 Observability\nv0.9.0"]
    M6 --> M7
    M7 --> M8["M8 Optional State Slots\nv0.9.0"]
    M7 --> M9["M9 Freeze\nv0.10.0-rc.1"]
```

## Additive `errc` Evolution (`mthread.core:result`)

`mthread::errc` is backed by `std::uint8_t` (7 values in `v0.2.0`: `ok`, `timed_out`, `cancelled`, `closed`, `invalid_argument`, `misuse`, `resource_exhausted`). Planned additions keep `sizeof(error) == 1` and preserve exception-free `std::formatter<errc>` / `std::formatter<error>`:

| Target Version | Checkpoint | Proposed `errc` Additions | Primary Consumers |
| :--- | :--- | :--- | :--- |
| `v0.3.0` | `v0.3.0-beta.1` | `would_block` *(decided — #2)* | `spsc_sender::try_put`, `spsc_receiver::try_get`, `oneshot_sender::try_put`, `oneshot_receiver::try_get`, `manager::try_run` *(M2)* |
| `v0.7.0` | `v0.7.0-alpha.2` | `io_error`, `connection_refused`, `connection_reset`, `broken_pipe`, `address_in_use`, `dns_failed` | `mthread.io:{tcp,udp,dns,signal}`, `mthread.sim.io` |
| `v0.7.0` | `v0.7.0-beta.1` | `not_found`, `permission_denied`, `already_exists`, `process_failed` | `mthread.io:{file,ipc,process}` |

`mthread.manager` adds **no** error codes of its own; it reuses `timed_out`, `cancelled`, `closed`, `misuse`, `would_block`, and `resource_exhausted`.

## Planned CMake Feature Options

Existing options in [FeatureOptions.cmake](../cmake/FeatureOptions.cmake): `MTHREAD_NO_EXCEPTIONS`, `MTHREAD_ENABLE_IO`, `MTHREAD_ENABLE_DIAG`, `MTHREAD_BUILD_TESTS`, `MTHREAD_BUILD_EXAMPLES`, `MTHREAD_BUILD_BENCHMARKS`, `MTHREAD_INSTALL`, `MTHREAD_WERROR`.

| Option | Target Version | Controls |
| :--- | :--- | :--- |
| `MTHREAD_ENABLE_MEMORY` | `v0.3.0` | `mthread.memory` (`MTHREAD_MEMORY_API`) |
| `MTHREAD_ENABLE_MANAGER` | `v0.3.0` (default `ON`) | `mthread.manager` (`MTHREAD_MANAGER_API`). Manager slices that compose optional modules (`sim`, `coro`, `io`, `par`) compile only when the matching option is also `ON`. |
| `MTHREAD_ENABLE_SIM` | `v0.4.0` | `mthread.sim` (`MTHREAD_SIM_API`) |
| `MTHREAD_ENABLE_CORO` | `v0.5.0` | `mthread.coro` (`MTHREAD_CORO_API`) |
| `MTHREAD_ENABLE_IO` *(exists)* | `v0.7.0` | `mthread.io` (`MTHREAD_IO_API`) and `mthread.sim.io` (`MTHREAD_SIM_IO_API`) |
| `MTHREAD_ENABLE_PAR` | `v0.8.0` | `mthread.par` (`MTHREAD_PAR_API`) |

Visibility macros in [macros.hpp](../include/mthread/macros.hpp) are kept strictly for active targets only; each planned `MTHREAD_<MOD>_API` macro (`MTHREAD_MEMORY_API`, `MTHREAD_MANAGER_API`, `MTHREAD_SIM_API`, `MTHREAD_CORO_API`, `MTHREAD_IO_API`, `MTHREAD_SIM_IO_API`, `MTHREAD_PAR_API`) is added when its sub-module target lands, following the `MTHREAD_<MOD>_SHARED` / `MTHREAD_<MOD>_EXPORTS` pattern.

## Cross-Cutting Design Decisions

### Resolved Decisions

| # | Target Version | Decision | Resolution |
| :--- | :--- | :--- | :--- |
| 1 | `v0.2.0` | `deadline` argument placement on payload verbs (`put_in`, `read_in`, `write_in`, `send_in`) | **Decided:** Standardize `deadline`-first everywhere; rename `v0.1.1` `queue<T>::put_in(value, d, tok)` to `put_in(d, value, tok)` in `v0.2.0` so `v0.3.0`–`v0.9.0` stay strictly additive. |
| 2 | `v0.3.0` | Error code returned by non-blocking `try_put` / `try_get` when full or empty | **Decided:** Add `errc::would_block` in `v0.3.0` alongside its first consumers (distinguishing full/empty from `errc::closed` and `errc::timed_out`). |
| 3 | `v0.3.0` | Channel handle topology for `spsc_queue<T>`, `oneshot<T>`, `watch<T>` | **Decided:** Split into move-only `(sender, receiver)` pairs returned by `T::create(...)`; dropping either half closes the channel. |
| 8 | `v0.2.0` | `mthread.diag:stacktrace` backend when `std::stacktrace` is unavailable | **Decided:** **(b)** Optional platform unwind inside GMF-quarantined `diag/stacktrace.cpp`, with **(a)** empty stub fallback when unavailable/disabled. Use `_Unwind_Backtrace` (`<unwind.h>`) + `dladdr()` (`<dlfcn.h>`) on Android API 24+/Linux/macOS (avoiding `<execinfo.h>`, which Bionic added in API 33) with raw hex PC fallback, and `CaptureStackBackTrace` on Windows. Probe `MTHREAD_HAS_UNWIND_BACKTRACE` in `cmake/PlatformBackends.cmake` and expose `stacktrace::is_supported()`. Under `MTHREAD_NO_EXCEPTIONS=ON`, pass `-funwind-tables` only when `MTHREAD_HAS_UNWIND_BACKTRACE == 1` so `capture()` still yields frames. |
| 4 | `v0.3.0` | `watch_receiver<T>::await_change` lost-update protection | **Decided:** **(a)** Explicit `std::uint64_t seen_version` parameter on `await_change(seen_version, tok)` and `await_change_in(d, seen_version, tok)`. |
| 9 | `v0.3.0` | Visibility of `mthread.memory` (`slab`, `ebr`, `hazard_ptr`) | **Decided:** **(a)** Public module with stable API, gated by `MTHREAD_ENABLE_MEMORY` (default `ON`), re-exported by umbrella `mthread` when enabled, and usable by `mthread.manager` under the Manual-Equivalence Rule. |
| 10 | `v0.3.0` | Backwards-compatibility / alias policy for `v0.3.0` API-ergonomics changes | **Decided:** Hard renames and signature changes directly in `v0.3.0` with no temporary `[[deprecated]]` forwarders (pre-1.0 early development; document migration in `CHANGELOG.md`). |
| 11 | `v0.3.0` | OS-thread launcher naming (`mthread::run` / `mthread::scope`) | **Decided:** Rename `mthread::run(...)` → `mthread::spawn(...)` and `mthread::scope(...)` → `mthread::thread_scope(...)`; keep `worker_pool::run*`, `worker_pool::scope`, and `task_scope::run`. |
| 12 | `v0.3.0` | `worker_pool::scope()` called from a worker thread | **Decided:** **Option A** — keep `errc::misuse` on same-pool worker threads, add `worker_pool::in_worker() const noexcept -> bool`, and document the cross-pool blocking caution explicitly. `mthread.manager` uses `in_worker()` for its blocking-wait misuse guards. |
| 13 | `v0.3.0` | `worker_pool` shutdown verbs | **Decided:** Stopping a pool uses `stop()` (cancels all work and joins on external threads; non-blocking request-only on own worker), updated to return `[[nodiscard]] result<void>`. Keep `[[nodiscard]] result<void> close()` for graceful drain+join and document that no trailing `close()` is needed after `stop()`. |
| 14 | `v0.3.0` | Minor readability tweaks & additive helpers | **Decided:** Keep `stop_token::sleep(deadline) -> bool`; rename `latch::try_await()` → `latch::is_ready()`; templatize `deadline::remaining<Dur = duration>()`; guard `fail(errc)` / `fail(error)` against `ok` via `MTHREAD_REQUIRE` (when `!consteval`); add `cache_aligned<T>` `operator->`/`operator*`/`get()`, `stop_source::link`, `stop_token::on_request_weak`, and `notify_on_stop`. |
| 15 | `v0.3.0` | Role and boundaries of `mthread.manager` | **Decided:** Optional policy layer over `worker_pool`, grown slice by slice (M1–M9) as the primitives it composes become available. Governed by the Manager Design Charter above: optional leaf module, Manual-Equivalence Rule (public modules only), escape hatches with no manager-only types, policy-not-engine, same verbs, additive growth, parity proof per feature. Gated by the **Manual Parity** promotion gate. |
| 16 | `v0.3.0` | Tracked vs. untracked submission on the manager (M1) | **Decided:** **(a)** Everything submitted through `manager` is tracked; untracked fire-and-forget uses `manager.compute().post(...)` via the escape hatch. |
| 18 | `v0.3.0` | Pool adoption in `manager` (M1) | **Decided:** **(a)** Move-in only: `manager(worker_pool&&)` / `manager::create(worker_pool&&)`; manager owns shutdown. |
| 19 | `v0.3.0` | Manager lifecycle verb surface (M1) | **Decided:** **(a)** Mirror the pool: `close()` (drain + join), `stop()` (cancel + join), plus `shutdown_in(deadline)` (drain until `deadline`, returning `ok()` after `close()`, or forcing `root_stop` + `stop()` + join and returning `fail(errc::timed_out)`). |
| 17 | `v0.4.0` | Simulation executor shape for the manager (M3) | **Decided:** **(a)** Separate `sim_manager` type in `mthread.sim:manager` (compiled when `MTHREAD_ENABLE_SIM && MTHREAD_ENABLE_MANAGER`, without importing `mthread.manager`) mirroring the manager's surface over `sim_scheduler` so both `sim_manager` and users compose the same public tools. |
| 5 | `v0.5.0` | Return shape of `when_all`, `when_any`, `then`, `transfer` | **Decided:** **(a)** Always return lazy `co_task<...>` for coroutine composition (single coroutine task type, zero handle-duplication matrix). |
| 6 | `v0.5.0` | `strand` construction | **Decided:** **(a)** `strand(worker_pool&)` / `strand::create(worker_pool&)` (plus `strand(coro_scheduler)` for deterministic sim), keeping `mthread.exec` free of `MTHREAD_ENABLE_CORO`; `manager::strand()` forwards directly. |
| 21 | `v0.5.0` | Intrusive boundary hooks & async completion bridge for `mthread.coro` | **Decided:** Minimal additive non-virtual hooks in `mthread.core:stop` (`stop_waiter`, non-synchronous return when already stopped, reusing `runner_thread`) and `mthread.exec:task` (`task_waiter` with `running_waiter`, `task::try_get()`, `cancel_and_detach()`, `task_completer<T>` / `make_task_pair<T>()`, `worker_pool::post(priority, ...)` / `post_at(...)`), plus drop-safe `coro_scheduler` (`void (*)(void*, bool dropped) noexcept`). |
| 22 | `v0.5.4` / `v0.6.0` | Two-release clean-code & API-rework split + roadmap wave shift | **Decided:** Ship strictly non-breaking bugfixes/races/deadlocks/UAFs/perf in `v0.5.4` (`PATCH`), then ship monolith splits, internal deduplication, and targeted breaking API rework in `v0.6.0` (`MINOR`, shifting planned Wave 4 `mthread.io` → `v0.7.0`, Wave 5 `mthread.par` → `v0.8.0`, Wave 6 → `v0.9.0`, Wave 7 RC → `v0.10.0`; GA remains `v1.0.0`). |
| 23 | `v0.6.0` | Cross-module terminology & naming clashes (guards, reclaim, `stream<T>`) | **Decided:** Lock guards (`lock_guard`, `read_guard`, `write_guard`, `async_lock_guard`) use `.unlock()`, permit guards (`limit_guard`, `async_limit_guard`) keep `.release()`, and reclamation guards (`ebr_guard`, `hazard_guard`) keep `.reset()` (all exposing `.active()`, adding `.active()` alongside `is_pinned()` / `explicit operator bool()`); rename `ebr_domain::try_reclaim()` → `ebr_domain::reclaim()`, and rename `stream<T>` → `async_queue<T>` (`requires std::move_constructible<T>`, `T&&`/`const T&` overloads). |
| 24 | `v0.6.0` | `std::formatter<mthread::time_point, char>` IFNDR fix | **Decided:** Remove the standard-library-type specialization (`[namespace.std]/2`) and replace with `mthread::format_ns(time_point)` (casting to `mthread::duration` before printing `"ns"`). |
| 25 | `v0.6.0` | `stop_waiter`/`task_waiter` encapsulation & `stop_source::link` constness | **Decided:** Make intrusive node fields (`prev`, `next`, `registered`, `owner`) private with `friend` access, drop the `tok` param from `unregister_stop_waiter(stop_waiter& node)`, and make `stop_source::link(const stop_token&)` non-`const`. |
| 26 | `v0.6.0` | `sim_manager` Manual-Equivalence & `mthread.sim` cleanup | **Decided:** Expose public `sim_scheduler::as_coro_scheduler()` (in `mthread.sim`, since `mthread.sim` cannot reopen `coro_scheduler` in `mthread.coro`) and `make_sim_task_pair<T>()`, drop `friend class sim_manager` from `sim_scheduler`/`sim_task`, and tighten `scripts/check_manager_imports.py` to forbid `sim_detail::` and `friend class sim_manager` inside `sim/manager*`. |
| 27 | `v0.6.0` | Zero-surprise API normalization (`try_*`, submission errors, `oneshot`, `post_at`, `ebr_guard`, shutdown verbs) | **Decided (Cunningham — "Zero WTFs"):** Standardize all non-blocking `try_*` verbs (including `try_hold()` / `try_hold_shared()`) on `result<T>` (`errc::would_block` / `errc::closed` / `errc::misuse`, removing silent `std::nullopt` on self-re-entry); unify `worker_pool::run*` and `manager::run*` to return `result<task<R>>` consistently; make `ebr_guard` immovable; remove non-blocking-yet-faked `oneshot_sender::put()`/`put_in()`, keeping `try_put()` only; align `post_at(priority, time_point, ...)` with `run(priority, ...)`; keep `schedule_coro()` public alongside documented `release_handle()`; and unify graceful-drain (`close()`) vs. cancel-and-join (`stop()`) semantics across `worker_pool`, `async_scope`, and `manager`. |
| 28 | `v0.6.0` | Single-responsibility handle & executor decomposition (`task<T>`, `schedule_handle`, timer boundary) | **Decided (Stroustrup — "Does One Thing Well"):** Decompose `task_shared_base` so `task<T>` is strictly a one-shot completion handle (removing `owned_thread`, `scope_ref`, and `is_repeating` bloat); return a dedicated move-only `schedule_handle` from `run_every()` (aligned with `v0.7.0`'s `timer_handle`); isolate OS-thread ownership for `mthread::spawn()` into a thin non-virtual side-state invoked via a `void (*join_fn)(task_shared_base*) noexcept` pointer (zero `os_thread` overhead on pooled tasks); and separate delayed/repeating timer scheduling from Chase-Lev work-stealing inside `mthread.exec`. |
| 29 | `v0.6.0` | Unified policy core for `manager` and `sim_manager` | **Decided (Stroustrup + Zero Divergence):** Keep `mthread.sim:manager` inside `mthread.sim` (preserving module independence when `MTHREAD_ENABLE_MANAGER=OFF` and Manager Charter Rule 1) and share a single zero-virtual, concept-parameterized policy engine via private cross-target header `src/mthread/manager/basic_manager.hpp` (CMake `PRIVATE` include dir on `mthread_manager` and `mthread_sim`, never installed or exported, matching `chase_lev.hpp` / `eventcount.hpp` / `spsc_ring.hpp` / `oneshot_ctrl.hpp`). Both `manager` (`pool_backend`) and `sim_manager` (`sim_backend`) share one admission/tracking/Join-Before-Stop state machine and one TLA+ proof (`specs/async_scope_teardown.tla`). |
| 30 | `v0.6.0` | Prose-first `.cppm` interfaces, explicit state transitions & unified coroutine wait queue | **Decided (Booch — "Reads Like Well-Written Prose"):** Structure every public `.cppm` interface as a 60-second reading surface (public contract at top, non-template bodies in `.cpp`, template plumbing isolated in private `:detail` partitions); replace scattered boolean flag combinations in `task_shared_base` and `manager_state` with named state-transition functions mirroring the TLA+ specs; and collapse duplicated coro waiter/timer/cancel logic across `async_event`, `async_lock`, `async_limit`, and `async_queue` into one shared `cancellable_wait_queue` (`waiter_detail.hpp`). |
| 31 | `v0.6.0` | Type-enforced invariants, contributor reading path & Readability promotion gate | **Decided (Feathers — "Written by Someone Who Cares"):** Enforce lock-ordering invariants (`stop_hook` before mutex; `pool_shared::mtx -> task_shared_base::mtx`) via debug-mode lock-hierarchy assertions (`src/mthread/core/lock_order.hpp`) and RAII `submit_scope` tokens; add a 1-page Contributor Reading Path to `CONTRIBUTING.md`; and promote **Readability & Complexity** to the 9th Mandatory Promotion Gate (`readability-function-cognitive-complexity` in `.clang-tidy` + `.cppm` LOC/detail-leak budgets in `scripts/CheckHygiene.py`). |

### Open Decisions

Resolve each open decision before starting its owning milestone:

| # | Target Version | Decision | Options |
| :--- | :--- | :--- | :--- |
| 7 | `v0.7.0` | `io_driver` threading model & OS error preservation | **(a)** Thread-per-core driver vs. shared driver, and **(b)** pure `errc` vs. `errc` + optional OS error detail inside `mthread.io`. The manager's defaults (M5) pick a model, but users can still construct `io_driver` by hand. |
| 20 | `v0.9.0` | Typed shared-state slots on the manager (M8) | **(a)** Ship `mthread.manager:state` from the earlier slot/handle draft, with prerequisites: a cross-slot nested-access guard (callback holding slot A must not acquire slot B outside `lock_all`), `slot_handle` layout independent of `NDEBUG`, and `lock_all` shipping first in `mthread.sync`, or **(b)** defer to a post-`1.0` additive `MINOR`. **Non-blocking for GA either way.** |

## Historical & Current Milestones (`v0.0.1` – `v0.2.0`)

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

### `v0.2.0` — Wave 1A: Sync Extensions, Work-Stealing Pool & `put_in` Normalization (`v0.2.0` tag `3ff91ca`; 16/16 CI jobs green on `9c108fa`)
- **Depends On:** `v0.1.1`
- **API Impact:** Wave 1A breaking change — renamed `queue<T>::put_in(value, d, tok)` to `put_in(d, value, tok)` (decision #1). Post-`v0.2.0-beta.1` API-ergonomics review items are resolved as decisions `#10`–`#14` for `v0.3.0`.
- **Archive:** [archive/v0.2.0-release-summary.md](archive/v0.2.0-release-summary.md) and [CHANGELOG.md](../CHANGELOG.md).
- **Checkpoints:** `v0.2.0-alpha.1` (`e09193e`: sync extensions + `put_in` rename), `v0.2.0-beta.1` (`cbe81c5`/`46651a3`: work-stealing scheduler + affinity + `stacktrace`), `b62a68b` (private support module refactor), `c4ebd76` (`v0.2.0` release polish & archive), followed by `v0.2.0` housekeeping (`scripts/RunModelCheck.py`, `ci-model-check.yml`, `ci-matrix.yml` fix, CMake `PRIVATE` visibility for `exec/{chase_lev,eventcount}.hpp`, annotated tag `v0.2.0`).
- **Shipped Deliverables:**
  - Private non-re-exported support modules `mthread.time`, `mthread.fn`, `mthread.wait`, `mthread.os`; umbrella `mthread` (`mthread.cppm.in` + `mthread.cpp` ABI anchor — `time`/`fn`/`mthread` moved off `module :private;` in post-tag `3ed8bbe`); `extern "C" mthread_on_assert_fail`; `mthread::abi` anchors; 6 negative compile-fail encapsulation tests.
  - `mthread.sync:{rw_lock,latch,barrier,sharded_counter}` (`MTHREAD_SYNC_API`): writer-preferring `rw_lock` with full writer+reader re-entry tracking, atomic CAS fast-path `latch` (`try_await`, `arrive_and_await*`), reusable `barrier` (`arrive_and_drop`), and hardware-sized `cache_aligned` `sharded_counter` (`take()`).
  - `mthread.exec`: Chase-Lev work-stealing deque (`src/mthread/exec/chase_lev.hpp`, CMake `PRIVATE` visibility, Lê et al. 2013 `seq_cst` fence in `pop()`), 3-hop LIFO fast-slot (capped at 3 consecutive pops), sharded priority injection lanes with `100ms`/`250ms` aging, 3-stage spin/yield/park two-phase `eventcount` (`src/mthread/exec/eventcount.hpp`, CMake `PRIVATE` visibility, `<= 24h` Android Bionic park cap), `xoshiro128++` victim selection, opt-in `affinity_policy` (default `none`), and GMF-quarantined `os/affinity.cpp`.
  - `mthread.diag:stacktrace` + GMF-quarantined `diag/stacktrace.cpp` (`MTHREAD_DIAG_API`, decision #8: `std::stacktrace`, `_Unwind_Backtrace` + `dladdr()` + optional `__cxa_demangle`, `CaptureStackBackTrace`, or empty stub fallback; exposes `stacktrace::is_supported()`; `-funwind-tables` under `MTHREAD_NO_EXCEPTIONS=ON` only when `MTHREAD_HAS_UNWIND_BACKTRACE == 1`).
  - `benchmarks/bench_pool_scaling.cpp`, `specs/{chase_lev_deque,eventcount}.tla`, and shared-header GenMC litmus tests (`tests/model_check/litmus_{chase_lev,eventcount,eventcount_multi}.cpp`).
- **Weak-Memory CI Gate *(Closed on `9c108fa`; GenMC bumped to `v0.20.0`)*:** Both TLC specs (`chase_lev_deque.tla`, `eventcount.tla`) and all three GenMC `v0.20.0` (`-std=c++23`, cached `Release` install prefix) litmus tests (`chase_lev`, `eventcount`, `eventcount_multi`) pass in `.github/workflows/ci-model-check.yml` (originally closed on `9c108fa` with `v0.19.0`).

## Completed & Planned Milestones (`v0.3.0` – `v1.0.0`)

All signatures below are proposals until implemented and frozen at `v0.10.0-rc.1`.

### `v0.3.0` — Wave 1B: Memory Reclamation, Lock-Free Channels & Manager Core (`mthread.memory`, `mthread.sync`, `mthread.manager`) *(Completed — `b8ad436`; 16/16 CI jobs green)*
- **Depends On:** `v0.2.0`
- **API Impact:** Pre-1.0 breaking API-ergonomics pass (decisions #10–#14, no deprecated aliases) plus additive `errc::would_block`, ergonomic helpers, and new Wave 1B modules/partitions (`mthread.manager` is a new additive module).
- **Resolved API Ergonomics Surface (decisions #10–#14):**
  - **New APIs (additive):**
    - `mthread.core:cache_line` — `cache_aligned<T>::operator->()`, `operator*()` (`&`, `const&`, `&&`, `const&&`), and `get()` (`&`, `const&`), keeping `T value{};` as sole data member (aggregate, standard-layout, `sizeof == cache_line_size`).
    - `mthread.core:stop` — `stop_source::link(const stop_token& parent) const` (cycle-free `std::weak_ptr<stop_state>` forwarding with expired-entry pruning; no `stop_hook` required).
    - `mthread.core:stop` — `stop_token::on_request_weak(std::weak_ptr<T> owner, Fn&& fn) const -> stop_hook` (noexcept callback invoked only if `owner` is still alive).
    - `mthread.sync:event` — `notify_on_stop(const stop_token& tok, event& ev) -> stop_hook` (weak-pointer wake helper kept in `mthread.sync` so `mthread.core` stays acyclic).
    - `mthread.exec:worker_pool` — `[[nodiscard]] bool worker_pool::in_worker() const noexcept`.
  - **Changed APIs (signatures, names, contracts, docs):**
    - `mthread::run(Fn&&, Args&&...)` → `mthread::spawn(Fn&&, Args&&...)` (`mthread.exec:task`; dedicated OS thread outside any `worker_pool`).
    - `mthread::scope(Fn&&)` → `mthread::thread_scope(Fn&&)` (`mthread.exec:scope`; spawns OS threads per `s.run(...)`).
    - `worker_pool::stop() noexcept` (`void`) → `[[nodiscard]] result<void> worker_pool::stop() noexcept` (cancels all work and joins on external threads; returns `ok()` non-blockingly on own worker; no trailing `close()` needed).
    - `latch::try_await() const noexcept` → `latch::is_ready() const noexcept` (`mthread.sync:latch`; matches `event::is_set()` predicate naming).
    - `deadline::remaining() const noexcept` → `template <typename Dur = duration> [[nodiscard]] Dur remaining() const noexcept` (`mthread.core:time`; matches `stopwatch::elapsed<Dur>()`, returning `Dur::max()` for `deadline::never()` and `Dur::zero()` when expired).
    - `fail(errc code)` / `fail(error err)` (`mthread.core:result`) — add runtime `MTHREAD_REQUIRE` rejecting `errc::ok` (guarded with `if !consteval`).
    - Documentation clarifications: `stop_token::sleep(deadline) -> bool` retained as the loop-friendly boolean wait helper; `rw_lock::try_hold_shared()` returning `std::nullopt` on self-re-entry vs. `errc::misuse` on fallible overloads; `worker_pool::scope()` same-pool `errc::misuse` + cross-pool blocking caution; `stop_hook` member-destruction-order RAII rule.
  - **Removed APIs (hard renames; no `[[deprecated]]` aliases):**
    - `mthread::run(...)` (replaced by `mthread::spawn(...)`)
    - `mthread::scope(...)` (replaced by `mthread::thread_scope(...)`)
    - `latch::try_await()` (replaced by `latch::is_ready()`)
    - `void worker_pool::stop()` signature (replaced by `[[nodiscard]] result<void> worker_pool::stop()`)
    - Non-template `deadline::remaining()` overload (replaced by `remaining<Dur = duration>()`)
  - **Unchanged (intentionally preserved):** `worker_pool::close()` (`[[nodiscard]] result<void>` graceful drain+join), `worker_pool::run*`, `worker_pool::scope`, `task_scope::run`, `stop_token::sleep(deadline) -> bool`, `cache_aligned<T>::value`, and explicit `fail(errc::...)` (no implicit `errc -> result<T>` conversion).
- **Checkpoints:**
  - `v0.3.0-alpha.1` — API-ergonomics pass (decisions #10–#14) *(completed & tagged)*.
  - `v0.3.0-alpha.2` — `slab`, `ebr`, `hazard_ptr` *(implemented; decision #9 resolved as public module)*.
  - `v0.3.0-beta.1` — `errc::would_block`, `spsc_queue`, `oneshot`, `watch` *(implemented; decision #4 resolved as explicit `seen_version`)*.
  - `v0.3.0-beta.2` — **Manager M1: Core Runtime** *(implemented; decisions #16, #18, #19 resolved)*.
  - `v0.3.0-beta.3` — **Manager M2: Blocking Pool, Topology & Admission** *(implemented; additive `pool_options.{affinity_offset,affinity_count}`)*.
- **Targets / Deliverables:**
  - `mthread.core:result`: add `errc::would_block` (decision #2)
  - `mthread.memory:{slab,ebr,hazard_ptr}` (`MTHREAD_MEMORY_API`, gated by `MTHREAD_ENABLE_MEMORY`): 64B–1024B thread-local slab arenas with lock-free MPSC remote-free inboxes, Epoch-Based Reclamation, and bounded-memory hazard pointers (visibility per decision #9)
  - `mthread.sync:{spsc_queue,oneshot,watch}` (`MTHREAD_SYNC_API`): split move-only `(sender, receiver)` pairs (decision #3); `mthread::queue<T>` remains the sole public MPMC queue name
  - `mthread.manager:{options,runtime,tracking,shutdown}` (M1) and `mthread.manager:{topology,admission}` (M2) (`MTHREAD_MANAGER_API`, gated by `MTHREAD_ENABLE_MANAGER`), plus `scripts/check_manager_imports.py` and `tests/unit/test_manager_parity.cpp` (Manual Parity gate)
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
  - **Manager M1 — Core Runtime (`v0.3.0-beta.2`):**
    ```cpp
    // mthread.manager:options
    struct manager_options {
        std::size_t compute_threads{0};   // 0 = hardware concurrency
        pool_options compute{};           // forwarded verbatim to the compute worker_pool
    };

    // mthread.manager:runtime
    class manager {
    public:
        manager();                                        // defaults: hardware-sized compute pool
        explicit manager(manager_options opts);
        explicit manager(worker_pool&& adopted);          // decision #18
        [[nodiscard]] static result<manager> create(manager_options opts = {});
        [[nodiscard]] static result<manager> create(worker_pool&& adopted);

        // Escape hatches: the same public objects a user can build by hand
        [[nodiscard]] worker_pool& compute() noexcept;
        [[nodiscard]] stop_token token() const noexcept;  // root token; requested by stop() and by the forced phase of shutdown_in()

        // Tracked submission: same verbs, argument order and return types as worker_pool
        //   run(fn, args...), run(priority, fn, args...), run_after, run_at, run_every, post, scope(fn)
        // run_every registrations are cancelled at shutdown and never block wait_idle.

        // Tracking (built only from public sync primitives)
        [[nodiscard]] std::size_t in_flight() const noexcept;                       // advisory snapshot
        [[nodiscard]] result<void> wait_idle(const stop_token& tok = {});           // errc::misuse from a compute worker
        [[nodiscard]] result<void> wait_idle_in(deadline d, const stop_token& tok = {});

        // Lifecycle (verbs mirror worker_pool, decisions #13 and #19)
        [[nodiscard]] result<void> close();                  // graceful drain + join
        [[nodiscard]] result<void> stop() noexcept;          // request root stop, cancel + join
        [[nodiscard]] result<void> shutdown_in(deadline d);  // drain until d, then request root stop, cancel + join
    };
    ```
    - **By-hand parity:** `worker_pool` + `stop_source` + a counter wrapper around submitted callables + `close()` / `stop()`.
    - **Teardown contract:** `~manager()` performs `stop()` semantics; a manager never leaks threads, and tasks submitted through it never outlive it.
  - **Manager M2 — Blocking Pool, Topology & Admission (`v0.3.0-beta.3`):**
    ```cpp
    // additions to mthread.manager:options
    struct manager_options {
        // ... M1 fields ...
        std::size_t blocking_threads{0};  // 0 = no blocking pool
        pool_options blocking{};
        topology_policy topology{topology_policy::none};  // derives each pool's pool_options / affinity_policy
    };

    // additions to manager
    [[nodiscard]] bool has_blocking() const noexcept;
    [[nodiscard]] worker_pool& blocking() noexcept;       // MTHREAD_REQUIRE(has_blocking())
    // run_blocking(fn, args...) -> task<...>             // same forms as run

    class task_class;                                     // copyable token, valid only for the issuing manager
    [[nodiscard]] result<task_class> add_class(std::size_t max_concurrent);   // backed by mthread::limit

    // Admission happens at submit time, never inside a worker.
    // result<task<R>> run(task_class, fn, args...)                 // waits for admission
    // result<task<R>> run_in(deadline d, task_class, fn, args...)  // bounded wait
    // result<task<R>> try_run(task_class, fn, args...)             // errc::would_block when the cap is reached
    ```
    - Admission failures are `timed_out`, `cancelled`, `would_block`, or `closed`; blocking admission from a compute worker returns `errc::misuse` (via `in_worker()`).
    - The class permit is released when the task finishes.
    - **By-hand parity:** acquire a `limit_guard` and move it into the submitted callable; construct two `worker_pool`s.
    - **Topology rule (Manual-Equivalence):** `topology_policy` may only set public `pool_options` / `affinity_policy`. If disjoint core sets cannot be expressed through them, `pool_options` is extended additively so users can do the same by hand.
- **Constraints:** `slab`, `ebr`, and `hazard_ptr` support `-fno-exceptions -fno-rtti` with zero virtual calls across module boundaries; ring indices aligned to `cache_line_size`. `mthread.manager` imports public modules only, contains zero `virtual`, and supports `-fno-exceptions -fno-rtti`.
- **Exit Gate:** GenMC model checks verify lock-free channels; ABA stress tests and retired hazard-pointer node checks pass with zero leaks under ASan/LSan; `compile_fail` verifies non-copyable `(sender, receiver)` halves. **Manager:** Manual Parity gate green (every M1/M2 capability has a passing by-hand equivalent test); TSan shutdown stress with concurrent submitters racing `close()` / `stop()` / `shutdown_in()` shows no data race, no lost task, and no use-after-destroy; `compile_fail` verifies `manager` is non-copyable and that private support modules cannot be reached through it; `-DMTHREAD_ENABLE_MANAGER=OFF` build passes the full suite.

### `v0.4.0` — Wave 2: Deterministic Simulation Core & Fault Injection (`mthread.sim`) *(Tagged — `67aa3e8`)*
- **Depends On:** `v0.2.0` *(can progress in parallel with `v0.3.0`; the manager slice M3 additionally needs `v0.3.0-beta.2`)*
- **API Impact:** Additive.
- **Checkpoints:** `v0.4.0-alpha.1` (`scheduler`, `clock`), `v0.4.0-beta.1` (`faults`, `tests/sim/` CI sweep), `v0.4.0-beta.2` (**Manager M3: `sim_manager`**).
- **Targets / Deliverables:** `mthread.sim:{scheduler,clock,faults}` (`MTHREAD_SIM_API`, gated by `MTHREAD_ENABLE_SIM`), `tests/sim/` deterministic cancellation/race suites, deterministic race examples, and `mthread.sim:manager` (`sim_manager`, requires `MTHREAD_ENABLE_MANAGER=ON`; shape per decision #17).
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
  - `fault_policy` configures deterministic delay ranges, drop probabilities, and injected `errc` codes and attaches directly to a `sim_scheduler` (or `sim_io_driver` in `v0.7.0`) with zero global state.
  - **Manager M3 (proposed):** `sim_manager` mirrors the manager's submit / track / lifecycle surface (`run*`, `post`, `in_flight`, `wait_idle_in`, `close`, `stop`, `shutdown_in`) on a `sim_scheduler`, so the same shutdown tests run against both the real manager and `sim_manager`. **By-hand parity:** drive `sim_scheduler` directly.
- **Constraints:** Zero hidden global RNG or wall-clock calls inside `mthread.sim`.
- **Exit Gate:** Identical 64-bit `--seed` produces bit-identical scheduling traces; 10,000 randomized cancellation and close schedules execute deterministically under 30 seconds in CI; the same sweep includes randomized `close` / `stop` / `shutdown_in` races on `sim_manager` (**Manager Shutdown Determinism** gate).

### `v0.5.0` — Wave 3: Coroutines, Async Sync, Strands & Combinators (`mthread.coro`) *(Completed — `78738c3`; 16/16 CI jobs green)*
- **Depends On:** `v0.3.0`, `v0.4.0`
- **API Impact:** Additive.
- **Checkpoints:** `v0.5.0-alpha.1` (`co_task`, `async_scope`, `sync_wait`, `stream`), `v0.5.0-alpha.2` (`async_lock`, `async_limit`, `async_event`, `strand`, cooperative budgeting), `v0.5.0-beta.1` (`combinators`), `v0.5.0-beta.2` (**Manager M4: Coroutine Runtime**).
- **Targets / Deliverables:** `mthread.coro:{co_task,async_scope,sync_wait,stream,async_lock,async_limit,async_event,strand,combinators}` (`MTHREAD_CORO_API`, gated by `MTHREAD_ENABLE_CORO`), `specs/async_scope_teardown.tla`, `tests/sim/` cancellation/fairness suites, and `mthread.manager:coro` (M4, requires `MTHREAD_ENABLE_CORO=ON`).
- **Proposed Public API:**
  - Single coroutine task type `co_task<T>` (`co_await` consumes it and yields `result<T>`). Existing `mthread::task<T>` gains an awaiter adapter without adding a second coroutine task type.
  - `async_scope` mirrors `task_scope` (`run`, `token`, `cancel_all`) with structured `co_await` join on exit.
  - `sync_wait(co_task<T>, tok)` / `sync_wait_in(d, co_task<T>, tok)` bridge back to blocking callers.
  - `stream<T>` yields `co_await get(tok)` / `co_await get_in(d, tok)` and ends with `errc::closed`.
  - `async_lock` and `async_limit` (`async_limit(n)` / `create(n)`) offer `co_await hold(tok)`, `co_await hold_in(d, tok)`, `try_hold()` returning RAII guards; `async_event` offers `set`, `reset`, `is_set`, `co_await await(tok)`, `co_await await_in(d, tok)`.
  - `strand` *(construction per decision #6)* offers `run` and `post` matching `worker_pool`, plus `co_await` integration.
  - `when_all`, `when_any`, `then`, and `transfer` *(return shape per decision #5)* consume move-only handles, accept a trailing `stop_token = {}`, and yield `result<...>`.
  - **Manager M4 (proposed):** `manager::run(co_task<T>)` overload scheduling onto `compute()`; `manager::strand()` forwarding to the decision-#6 construction; `manager::async_scope()` whose scope token is linked to the manager's root token; manager shutdown cancels and joins live `async_scope`s before pools stop. **By-hand parity:** build `async_scope` / `strand` on `compute()`.
- **Constraints:** Symmetric transfer prevents stack overflow; intrusive coroutine-frame waiter nodes avoid heap allocation during contended handoffs; zero `unhandled_exception()` throws under `MTHREAD_NO_EXCEPTIONS=1`.
- **Exit Gate:** `specs/async_scope_teardown.tla` verified (extended to cover manager shutdown with suspended coroutines); 100,000-deep immediately-ready `co_await` chain runs in constant stack space; zero heap allocations on contended async handoffs and composed pipelines (verified via overridden `operator new`); zero dangling-reference UB under ASan; deterministic `tests/sim/` fairness tests pass; manager shutdown with suspended coroutines leaks no frames; Manual Parity green for M4.

### `v0.5.1` — Wave 3 Patch: Coroutine Timer, Waiter Lifetime & Stop Ordering Fixes (Completed — 16/16 CI jobs green on `09dac61`)
- **Depends On:** `v0.5.0`
- **API Impact:** Non-breaking patch (strict bugfixes only).
- **Fixes:** Wake stranded timed awaiters with `errc::cancelled` when a scheduler drops queued timers (`timer_cell_thunk`); replace throwing/aborting `std::make_shared<timer_cell>()` inside `noexcept await_suspend` with intrusive `new (std::nothrow)` `timer_cell_ptr` (`errc::resource_exhausted` on OOM); unlink waiter nodes on timeout/drop/destroy across `async_event`, `async_lock`, `async_limit`, and `stream`; move `coro_scheduler::from_pool()` and its private `drop_safe_thunk` guard into `coro.cpp` (plus `drop_armed` in `sim_coro_drop_thunk`) so rejected `post()`/`post_at()` calls never invoke `fn(arg, true)`; request `root_stop` before marking `stopping` or requesting `close_stop` in `stop_manager()`.

### `v0.5.2` — Wave 3 Patch: `async_scope` Intrusive Refcounts, Branch Workflow & Fast `dev` CI (Completed — 16/16 CI jobs green on `d087675`)
- **Depends On:** `v0.5.1`
- **API Impact:** Non-breaking patch (bugfixes, docs, and CI/workflow updates only).
- **Fixes & Changes:** Replace `async_scope_state`'s `std::shared_ptr` / `std::weak_ptr` control block with intrusive `async_scope_ctrl` strong/weak refcounts for TSan (`0cb96da`); guard `scope_state_ptr::operator->()` with `MTHREAD_REQUIRE(ctrl_ != nullptr && ctrl_->payload.has_value());` to resolve `clang-tidy` `bugprone-unchecked-optional-access` (PR #2); migrate to the `main` + `dev` workflow with `protect-main` and `protect-version-tags` Repository Rulesets and `CONTRIBUTING.md` docs (PR #1); run fast presets on `dev` while keeping all 16/16 CI checks on `main`.

### `v0.5.3` — Wave 3 Patch: Manager `stop()`/Admission Race Fix (Completed — `00a2c92`)
- **Depends On:** `v0.5.2`
- **API Impact:** Non-breaking patch (strict bugfix only).
- **Fixes:** Unconditionally re-check `cancelled > closed` after `limit::hold_in()` in `acquire_class_permit()` (`admission.cppm`) and check `caller_tok.requested() || state_->root_stop.stop_requested()` before `try_enter_submit()` in `admit_and_run()` (`runtime.cppm`) so concurrently freed permits never admit tasks after `stop()` / `close()` / caller cancellation; remove unused `hold2_release` and `500ms` caps in `tests/unit/test_manager.cpp` (PR #6).

### `v0.5.4` — Wave 3 Patch: Cross-Module Bugfixes, Races, UAFs & Hot-Path Fixes *(Current)*
- **Depends On:** `v0.5.3`
- **API Impact:** Non-breaking patch (strict bugfixes, safety hardening, and internal performance fixes only; zero breaking public API changes).
- **Planned Fixes:**
  - **`core` / `time` / `fn` / `os` / `diag`:** destroy `stop_state` callbacks off-lock in `request_stop()` and `unregister_callback()`; switch `stop_state::requested` to `std::atomic<bool>`; guard null `stop_waiter::callback`; fix `saturating_duration` integer overflow / dead branch / false saturation; fix `unique_fn` move-assign/reset re-entrancy and null function pointers; switch `mthread_on_assert_fail` from `std::cerr` to `std::fprintf(stderr, ...)`; spawn into temporary in `os_thread::start()` before `reset()` and guard self-join; unify Android/Linux `os/affinity.cpp` pragmas and drop dead `<numa.h>`; fix `stacktrace` `skip + 1` wrap/truncation, `__cxa_demangle` throw leak, and `dli_saddr` offset check.
  - **`sync` / `memory`:** eliminate `retire()` double-alloc and UAF-on-OOM immediate `deleter(ptr)`; switch `memory::*::create()` to single-alloc nothrow intrusive refcounts and remove throwing `std::vector` growth under `-fno-exceptions` `noexcept` paths; prune expired TLS cache entries in `slab`/`ebr`; remove dead `g_next_hp_domain_id`/`domain_id` and dead exports (`signal_event_state`, `reclaim_hp_nodes`); fix `retire_hp_node()` double-lock; add debug owner-thread `MTHREAD_ASSERT` on `ebr_guard`; switch `sharded_counter::state_` from `shared_ptr` to `unique_ptr`; target the relevant CV in `spsc_sync_state::notify_waiters()`; validate `spsc_queue::create()` max capacity, fix `approx_size()` wrap, and add `std::launder`; add `oneshot_ctrl::abort_put()` rollback on throwing `emplace`; stop `rw_lock::try_hold()` writer barging over waiting writers.
  - **`exec`:** fix shutdown deadlock on enqueue rollback (`queued_count` 1→0 without `park_ec.notify(true)`); fix `finish_error` vs `scope_join_and_finish` lost-error race; route repeating-task cancellation through off-lock `finish_error(errc::cancelled)` so `notify_done_waiters()` fires; drain `shards` when external `stop()` upgrades an in-progress `close()`; fix `run_every` lvalue/rvalue trait mismatch and cv-stripped `is_result`; guard `chase_lev` power-of-two overflow; guard `!is_final` on non-void `execute_task_body` and reset moved-from `s->value`; remove dead `record_scope_error` export; separate hot atomics from mutexes in `eventcount`/`injection_shard`; skip appending to `scope_state::tasks` once `cancelled_all == true`; avoid double `clock::now()` in `run_after` and 1-thread affinity skip.
  - **`coro`:** capture `std::shared_ptr<strand_state>` in lazy `transfer(co_task<T>, strand&)` (dangling pointer UB fix); honor `dropped == true` in `resume_handle_thunk`, `strand::schedule()`, and `hop_awaiter::thunk`; fix `arm_timer_cell` double-alloc and false `errc::timed_out` reporting; defer `try_make_timer_cell()` until contention is confirmed under `state->mtx`; fix `sync_wait_in` to register `stop_waiter` on `linked_stop.token()` and preserve non-value task errors on race; guard throwing `T` move in `stream.cppm`; fix `strand::post` throwing `noexcept` termination and unlock/relock; use conditional `cv.notify_one()` in `coro_timer.cpp`.
  - **`sim` / `manager`:** fix `sim_manager::{wait_idle_in,shutdown_in,pump_coro_work}` silent `ok()` and discarded `sched_.close()`; link `root_stop` (and `repeating_stop`) in `sim_manager` non-coro wrappers and request `root_stop` before `stopping`/`close_stop`; fix `sim_manager::run_in` signed-overflow UB via saturating duration conversion; upgrade `sim_scheduler_state` to min-heap timers, O(1) pending/repeating counters, dirty-bucket sort, and slim fire-and-forget entries; fix `sim_task::failed` `MTHREAD_REQUIRE`, `next_entry_seq_`/`next_trace_seq_` split, `sim_rng::next_duration` bias, validate-before-alloc, `sim_scheduler::stop()` self-call cancel, and `fault_policy::error_rate_ppm` on coro thunks; dedup `manager::create` init plan, check `repeating_stop` in `manager::run_every`, and clamp `hardware_cpus >= 1`.
- **Exit Gate:** Regression tests for every fixed bug pass across `Verify.py --full`, `CheckHygiene.py`, `CheckVersionSync.py`, `CheckCacheLines.py`, `check_manager_imports.py`, `RunTidy.py`, and 16/16 CI checks on `main` (incl. TSan, TLC, GenMC `v0.20.0`, GCC 16, macOS, Windows, `Release Shared`, and LibFuzzer smoke).

### `v0.6.0` — Clean-Code Architecture Rewrite, Monolith Splits & Public API Rework *(Planned)*
- **Depends On:** `v0.5.4`
- **Guiding Principles:** Grounded in four Clean-Code pillars — **Stroustrup** (*does one thing well*), **Booch** (*simple, direct, reads like well-written prose*), **Feathers** (*written by someone who cares; peer understandability is the primary job*), and **Cunningham** (*each routine is pretty much what you expected — zero WTFs per minute*).
- **API Impact:** Intentional pre-1.0 clean-code architecture rewrite and breaking public API normalization (no `[[deprecated]]` forwarders; `### Upgrading from 0.5.4` migration table required in `CHANGELOG.md`). Shifts planned Waves 4–7 up by one minor (`mthread.io` → `v0.7.0`, `mthread.par` → `v0.8.0`, Wave 6 → `v0.9.0`, Wave 7 RC → `v0.10.0`).
- **Architectural Rewrites (Decisions #28–#31):**
  - **Single-Responsibility Handles & Executor Boundary (`mthread.exec`, Decision #28):**
    - Decompose `task_shared_base` so `task<T>` is strictly a one-shot completion handle (removing `owned_thread`, `scope_ref`, and `is_repeating` fields from the shared base).
    - Return a dedicated move-only `schedule_handle` (`cancel()`, `active()`, RAII cancel on drop) from `run_every()` instead of overloading `task<void>`, aligning early with `v0.7.0`'s `timer_handle`.
    - Isolate OS-thread ownership for `mthread::spawn()` into a thin non-virtual side-state invoked via a `void (*join_fn)(task_shared_base*) noexcept` pointer so pooled tasks pay zero OS-thread storage overhead.
    - Separate delayed/repeating timer scheduling (`pool_timer.cpp`) from Chase-Lev work-stealing and priority lanes (`pool_scheduler.cpp`, `pool_worker.cpp`, `pool_lifecycle.cpp`).
  - **Unified Policy Core for `manager` & `sim_manager` (Decision #29):**
    - Keep `mthread.sim:manager` inside `mthread.sim` and replace duplicated admission, tracking, scope-registry, and Join-Before-Stop logic with a single zero-virtual, concept-parameterized policy engine in private cross-target header `src/mthread/manager/basic_manager.hpp` (CMake `PRIVATE` include dir on `mthread_manager` and `mthread_sim`, never installed/exported).
    - Expose public `sim_scheduler::as_coro_scheduler()` and `make_sim_task_pair<T>()`, drop `friend class sim_manager`, and tighten `scripts/check_manager_imports.py` to allow `basic_manager.hpp` only while forbidding `sim_detail::` and `friend class sim_manager` in `sim/manager*`.
    - Both `manager` (`pool_backend`) and `sim_manager` (`sim_backend`) map 1-to-1 to the same TLA+ actions in `specs/async_scope_teardown.tla`.
  - **Prose-First `.cppm` Interfaces & Declarative State Machines (Decision #30):**
    - Structure every public `.cppm` interface as a 60-second reading surface: clean public declarations at the top, non-template bodies in `.cpp` units, and template plumbing isolated in private `:detail` partitions.
    - Replace scattered boolean flag combinations in `task_shared_base` and `manager_state` with explicit, named state-transition functions mirroring the formal specs.
    - Extract `src/mthread/coro/waiter_detail.hpp` (`intrusive_ptr<T>`, `intrusive_waiter`, `cancellable_wait_queue`, `timed_stop_awaiter_base`) so `async_event`, `async_lock`, `async_limit`, and `async_queue` read as concise declarative state machines over one shared, verified wait queue; reuse `mthread.wait` for 24h Bionic wait caps.
  - **Type-Enforced Invariants & Contributor Ergonomics (Decision #31):**
    - Add debug-mode lock-hierarchy assertions (`src/mthread/core/lock_order.hpp`) verifying `stop_hook` construction before mutex acquisition and `pool_shared::mtx -> task_shared_base::mtx` ordering in code rather than comments alone.
    - Replace manual `try_enter_submit()` / decrement pairs with an RAII `submit_scope` token so unbalanced `in_flight` accounting or missed `cancelled > closed` checks are structurally impossible.
    - Add a 1-page **Contributor Reading Path** in `CONTRIBUTING.md` tracing a task end-to-end (`manager::run` → `worker_pool` → `chase_lev` → `task<T>::get`) and enable the **Readability & Complexity** promotion gate.
- **Breaking Public API Normalization (Decisions #23–#27 — Zero WTFs):**
  - `mthread.diag:formatters`: remove IFNDR `std::formatter<mthread::time_point, char>`; replace with `mthread::format_ns(time_point)`.
  - `mthread.core:stop`: non-`const` `stop_source::link(const stop_token&)`; encapsulate `stop_waiter` intrusive fields (`prev`/`next`/`registered`/`owner`) and drop `tok` from `unregister_stop_waiter(stop_waiter&)`.
  - `mthread.sync` & `mthread.coro` guards & `try_*`: standardize *all* non-blocking `try_*` verbs (`try_hold`, `try_hold_shared`, `try_put`, `try_get`, `try_run`) on `result<T>` (`errc::would_block`, `errc::closed`, `errc::misuse` — eliminating silent `std::nullopt` on `rw_lock::try_hold_shared()` self-re-entry); lock guards use `.unlock()`, permit guards (`limit_guard`, `async_limit_guard`) keep `.release()`, and reclamation guards (`ebr_guard`, `hazard_guard`) keep `.reset()` (all exposing `.active()`).
  - `mthread.memory:ebr`: rename `ebr_domain::try_reclaim()` → `reclaim()`; make `ebr_guard` immovable.
  - `mthread.sync:guarded`: reorder `with(Fn&&, const stop_token& = {})`, add `[[nodiscard]]` and `const` overloads, collapse double heap allocation.
  - `mthread.sync:latch`: split middle-default `arrive_and_await*` into `(const stop_token& = {})` and `(std::ptrdiff_t n, const stop_token& = {})`.
  - `mthread.sync:oneshot`: remove non-blocking-yet-faked `put()`/`put_in()` on `oneshot_sender`; keep `try_put()` only.
  - `mthread.exec:{task,scope,worker_pool}`: unify `worker_pool::run*` to return `result<task<R>>` (matching `manager::run*`); move-only `[[nodiscard]] scoped_task<T>` with `valid()`, `try_get()`, and `MTHREAD_REQUIRE`; conditional `noexcept` on `task_completer::{set_value,set_result}`; encapsulate `task_waiter` intrusive fields; `[[nodiscard]]` on `task_scope::run`, `thread_scope`, `worker_pool::scope`; move optional `priority` first on `post_at(priority, time_point, ...)`; move `priority` into `:task`.
  - `mthread.coro`: rename `stream<T>` → `async_queue<T>` (`requires std::move_constructible<T>`, `T&&`/`const T&` overloads); fix `co_task::valid()` (`handle_ != nullptr`); hide `failed_allocation()`; move `default_coop_budget` to `:strand`; remove unused `strand::scheduler()` and `async_scope::make_closed()`; add public `schedule_coro()` (keeping `release_handle()` documented); change `transfer` to `const stop_token&` with ambient stop, `ctx.prio`, and completion-wins; enforce uniform `ready/done > cancelled > timed_out` across all coro awaiters; add `async_scope::{is_idle,join(tok),join_in(d,tok),wait_idle(tok)}`, `async_scope_ref::wait_idle_in` `stop_token`, and `strand::create(coro_scheduler, budget)`.
  - `mthread.sim` & `mthread.manager`: align graceful-drain (`close()`) vs. cancel-and-join (`stop()`) semantics across `worker_pool`, `async_scope`, `manager`, and `sim_manager`; add `[[nodiscard]]` on `sim_task<T>` and strict `in_task()` `errc::misuse` in `sim_task::get()`; add `sim_task_class::valid()`, `trace_truncated()`, `manager::post(priority, ...)`, `sim_manager::post(priority, ...)`, `const` `manager::{compute,blocking}()`, `[[nodiscard]] manager::scope()`; accept templated `std::chrono::duration<Rep, Period>` on `sim_clock::advance`, `sim_scheduler::run_for`, and `sim_manager::{run_in,wait_idle_in,shutdown_in}`; emit `sim_trace_kind::shutdown_timeout`; align `run_every(-1ms)` precedence and terminal-state `close()`/`shutdown_in()` idempotency; rename shadowed `task` param to `body`.
- **Internal Structural Decomposition & Shared Exports:**
  - Export additive `chrono_duration`, `saturating_duration`, `saturating_deadline`, `is_result_v`, `unwrap_result_t`, `deadline::operator<=>`, `stop_source::{valid,operator==}`, `version_info` defaults/`operator==`, `core_abi_version()`, and `MTHREAD_ABI_VERSION`.
  - Split `src/mthread/exec/exec.cpp` (1,320 LOC) into 8 `.cpp` units (`exec.cpp`, `task_state.cpp`, `schedule_state.cpp`, `scope_state.cpp`, `pool_scheduler.cpp`, `pool_timer.cpp`, `pool_worker.cpp`, `pool_lifecycle.cpp`) + 2 private headers (`pool_internal.hpp`, `exec_cache_line.hpp`).
  - Split `src/mthread/sync/sync.cpp` (888 LOC) into per-primitive `.cpp` units + `sync_wait_internal.hpp`.
  - Add shared `src/mthread/memory/{retire_list,tls_domain_cache}.hpp`.
  - Split `src/mthread/sim/scheduler.cppm` (1,218 LOC) into `sim_rng.hpp`, `sim_task.cppm`, and `sim_scheduler.{cppm,cpp}`, and replace `src/mthread/sim/manager.cppm` (1,066 LOC) with a thin `sim_backend.cppm` adapter over private cross-target `basic_manager.hpp`.
  - Evaluate converting internal manager partitions to non-exported internal partitions once Clang/GCC/MSVC `install(EXPORT)` compatibility is confirmed.
- **Intentionally Deferred:** `stacktrace` `std::span` return and new `errc` codes (defer to `v0.7.0` `mthread.io` expansion).
- **Exit Gate:** `test_coro_alloc.cpp` verifies 0 heap allocations on contended non-timed handoffs post-refactor; `test_manager_parity.cpp` and `test_sim_manager_parity.cpp` prove Manual-Equivalence using public APIs only; debug lock-order tests verify lock-hierarchy assertions trigger on reversed acquisition; **Readability & Complexity** gate passes (`clang-tidy` cognitive-complexity + `.cppm` LOC/detail-leak budgets); `compile_fail` covers all new contracts; `Verify.py --full`, all `-DMTHREAD_ENABLE_*=OFF` builds, `CheckHygiene.py`, `CheckVersionSync.py`, `CheckCacheLines.py`, `check_manager_imports.py`, `RunTidy.py`, and 16/16 CI checks on `main` pass.

### `v0.7.0` — Wave 4: Timing Wheel, Async I/O, Networking, Files, IPC & Processes (`mthread.io`, `mthread.sim.io`)
- **Depends On:** `v0.4.0`, `v0.6.0`
- **API Impact:** Additive (new I/O and OS `errc` codes listed above).
- **Checkpoints:**
  - `v0.7.0-alpha.1` — `timer_wheel`, `buffer_pool`, `io_driver`, `linux_uring.cpp`, `linux_epoll.cpp`, `mthread.sim.io`, `benchmarks/bench_timers.cpp`
  - `v0.7.0-alpha.2` — `bsd_kqueue.cpp`, `win_iocp.cpp`, `tcp`, `udp`, `dns`, `signal`
  - `v0.7.0-beta.1` — `file`, `ipc`, `process`
  - `v0.7.0-beta.2` — **Manager M5: I/O Runtime**
- **Targets / Deliverables:** `mthread.io:{timer,buffer,driver,tcp,udp,dns,signal,file,ipc,process}` (`MTHREAD_IO_API`) and `mthread.sim.io` (`MTHREAD_SIM_IO_API`), both gated by `MTHREAD_ENABLE_IO=ON`; `mthread.manager:io` (M5, requires `MTHREAD_ENABLE_IO=ON`); `sim_manager` gains `sim_io_driver` support.
- **Proposed Public API:**
  - `timer_wheel`: `schedule_after(duration, fn)` / `schedule_at(time_point, fn)` returning movable RAII `timer_handle` with `cancel()`.
  - `buffer_pool::create(count, bytes_per_buf)` leasing fixed byte spans (`std::span<std::byte>` / `std::span<const std::byte>`).
  - `io_driver::create(opts)` *(threading/error model per decision #7)*: `backend_name()`, `poll_in(d, tok)`, `wake()`, `close()`; mirrored by `sim_io_driver`.
  - `tcp_listener::create(endpoint)` -> `accept(tok)` / `accept_in(d, tok)`, `close()`; `tcp_stream::create(endpoint, tok)` / `create_in(d, endpoint, tok)` -> `read`/`read_in`, `write`/`write_in` (`deadline` first), `close()`.
  - `udp_socket::create(endpoint)` -> `send`/`send_in`, `receive`/`receive_in`, `close()`; `resolve(host, service, tok)` / `resolve_in(d, host, service, tok)`; `signal_waiter::create(signals)` -> `await(tok)` / `await_in(d, tok)`, `close()`.
  - `file::create(path, mode)` -> `read`/`read_in`, `write`/`write_in`, `close()`; `ipc_listener` / `ipc_stream` matching TCP naming (Unix domain sockets / Windows named pipes); `process::create(command, opts)` -> `await(tok)` / `await_in(d, tok)`, `terminate()`, `close()`, async stdio pipe handles.
  - **Manager M5 (proposed):** `manager_options.io` (default off); `manager::io() -> io_driver&` and `manager::timers() -> timer_wheel&` escape hatches; `run_after` / `run_at` may route to the owned `timer_wheel` when timer counts are large; blocking file work routes to the blocking pool when the backend lacks async file I/O; shutdown order extends to: stop accepting new work, drain, cancel, join pools, close the driver last. **By-hand parity:** `io_driver::create`, `timer_wheel`, and closing them in reverse order.
- **Constraints:** Runtime fallback from `io_uring` to `epoll` on `ENOSYS`/`EPERM`; all OS headers (`<liburing.h>`, `<sys/epoll.h>`, `<sys/event.h>`, `<winsock2.h>`, `<netdb.h>`, `<signal.h>`) quarantined strictly inside `.cpp` GMFs.
- **Exit Gate:** `benchmarks/bench_timers.cpp` handles 1M active timers with sub-microsecond insert/cancel; zero ASan use-after-free on in-flight cancellation; identical TCP/UDP/timeout/signal/IPC/process suite passes on Linux (`io_uring` + `epoll`), macOS (`kqueue`), and Windows (`IOCP`) with zero zombie processes or leaked descriptors, plus `mthread.sim.io` fault-injection tests; manager shutdown leaks no descriptors or timers; Manual Parity green for M5.

### `v0.8.0` — Wave 5: Data Parallelism & Task Dependency Graphs (`mthread.par`)
- **Depends On:** `v0.2.0` *(independent of `v0.4.0`–`v0.7.0`; the manager slice M6 additionally needs `v0.3.0-beta.3`)*
- **API Impact:** Additive.
- **Targets / Deliverables:** `mthread.par:{partitioner,algorithms,mdspan,task_graph}` (`MTHREAD_PAR_API`, gated by `MTHREAD_ENABLE_PAR`); `mthread.sync:lock_all` (standalone multi-lock over `guarded<T>` handles with deterministic acquisition order, duplicate rejection, and deadline/`stop_token` variants; prerequisite for M8); `mthread.manager:par` (M6, requires `MTHREAD_ENABLE_PAR=ON`).
- **Proposed Public API:**
  - Free functions `for_each`, `reduce`, `transform_reduce`, `scan`, and `sort` taking `(worker_pool&, range, ..., const stop_token& tok = {})` and returning `result<...>`.
  - `mdspan` overloads gated by `MTHREAD_HAS_STD_MDSPAN`.
  - `task_graph`: `add(fn) -> node_id`, `depends_on(node_id node, node_id dep)`, `run(worker_pool&, const stop_token& tok = {})`, `run_in(deadline d, worker_pool&, const stop_token& tok = {})`.
  - **Manager M6 (proposed):** `manager::for_each` / `reduce` / `transform_reduce` / `scan` / `sort` and `manager::run_graph(task_graph&)` are thin forwards to the `par` functions using `compute()` and `token()`. `par` never imports `mthread.manager`. **By-hand parity:** call `par::*(pool, ...)` with your own pool and token.
- **Exit Gate:** Near-linear scaling confirmed; dynamic DAGs propagate cancellation and errors cleanly; full `-fno-exceptions` parity verified; `lock_all` stress with opposite-order callers across 2, 3, and 4 locks shows zero deadlock under TSan; Manual Parity green for M6.

### `v0.9.0` — Wave 6: Diagnostics, Fuzzing & Debugger Tooling
- **Depends On:** `v0.7.0`, `v0.8.0`
- **API Impact:** Additive.
- **Targets / Deliverables:** `mthread.diag:{deadlock,metrics}` (`MTHREAD_DIAG_API`), GDB/LLDB/Natvis debugger scripts, `tests/fuzz/` LibFuzzer targets (including a manager shutdown/admission fuzz target), `.github/workflows/ci-stress-nightly.yml`, `mthread.manager:diag` (M7), and optionally `mthread.manager:state` (M8, decision #20).
- **Proposed Public API:**
  - `deadlock_detector`: opt-in `snapshot() -> std::optional<deadlock_report>` exposing lock-wait cycle edges (zero cost when disabled).
  - `metrics_snapshot` / `pool_metrics(const worker_pool&)`: read-only structs with `std::formatter` specializations in `mthread.diag:formatters`.
  - **Manager M7 (proposed):** `manager::metrics() -> manager_metrics` composing each owned pool's `pool_metrics` with in-flight count, per-class admission counters, and shutdown phase; debugger scripts can enumerate a manager's pools, classes, and in-flight tasks. **By-hand parity:** call `pool_metrics(pool)` on each pool.
  - **Manager M8 (optional, decision #20):** typed shared-state slots with compile-time directional handles on top of `guarded<T>` and `sync::lock_all`. Not a GA blocker.
- **Exit Gate:** Debugger scripts dump active tasks/pools cleanly; continuous LibFuzzer targets report zero crashes or hangs; Manual Parity green for M7 (and M8 if shipped).

### `v0.10.0` — Wave 7: Release Candidate — API Freeze, Docs & Packaging
- **Depends On:** `v0.9.0`
- **API Impact:** Freeze at `v0.10.0-rc.1` (no breaking changes afterward).
- **Deliverables:** Public API audit across `mthread` and all dotted sub-modules against the 5 conventions above **and the Manager Design Charter** (**Manager M9**: freeze the shipped manager surface), installable `MthreadConfig.cmake`, `packaging/` (`conanfile.py`, `vcpkg/portfile.cmake`, `mthread.cps.in`), and `docs/` (including a manager cookbook where every recipe is shown next to its by-hand equivalent).
- **Exit Gate:** Downstream `find_package(Mthread CONFIG REQUIRED)` builds succeed across Linux, macOS, and Windows (static and `BUILD_SHARED_LIBS=ON`); public API frozen for 1.0; every shipped manager capability has a passing by-hand parity test and a cookbook recipe.

### `v1.0.0` — Wave 8: General Availability & Stability Guarantee
- **Depends On:** `v0.10.0`
- **Deliverables:** Final RC bugfixes, signed release artifacts via `.github/workflows/release.yml`, updated `CHANGELOG.md`, `SECURITY.md`, and documented `1.x` SemVer and module-interface compatibility policy (the manager's module interface is covered; any manager capability without by-hand parity is removed or demoted to a post-`1.0` additive `MINOR`).
- **Exit Gate:** Zero open P0/P1 issues; 100% green matrix across CI sanitizers, GenMC model checks, ARM64/x86-64 stress suites, and deterministic sim sweeps.

---

## Mandatory Promotion Gates

| Gate | Active From | Tooling | What It Blocks |
| :--- | :--- | :--- | :--- |
| Module Hygiene | `v0.1.0` | CMake + Clang / GCC / MSVC | Any OS header leaking out of a Global Module Fragment, or internal details exposed as public API. |
| Memory & Thread Safety | `v0.1.0` | TSan, ASan, UBSan, LSan | Data races, coroutine use-after-free, unjoined threads, or leaked EBR/slab blocks. |
| Weak-Memory Correctness | `v0.2.0` | GenMC + ARM64 CI runners | Broken `memory_order_relaxed` / `acq_rel` assumptions that only fail on non-x86 hardware. |
| Exception-Free Parity | `v0.1.0` | Target-scoped `-fno-exceptions -fno-rtti` | Accidental `throw` or RTTI creeping into `std::expected` / `result<T>` code paths. |
| Cache-Line Discipline | `v0.1.0` | `test_layout.cpp` + `scripts/CheckCacheLines.py` | Regressions placing two hot contended atomics on the same cache line. |
| Manual Parity | `v0.3.0` (from M1) | `tests/unit/test_manager_parity.cpp`, `scripts/check_manager_imports.py`, `compile_fail` `manager_private_*` cases | Any manager capability that imports private support modules (`mthread.{time,fn,wait,os}`) or includes private `mthread_exec` headers (`chase_lev.hpp`, `eventcount.hpp`), returns a manager-only task/handle type, or lacks a by-hand equivalent test and documented recipe. |
| Deterministic Replay | `v0.4.0` | `tests/sim/` `--seed` sweep | Non-determinism or flaky cancellation/shutdown ordering bugs. |
| Manager Shutdown Determinism | `v0.4.0` (from M3) | `tests/sim/` manager `close` / `stop` / `shutdown_in` race sweep | Non-deterministic, leaking, or deadlocking manager shutdown orderings. |
| Readability & Complexity | `v0.6.0` | `.clang-tidy` (`readability-function-cognitive-complexity`) + `scripts/CheckHygiene.py` `.cppm` interface budgets | Overgrown monolithic units, leaked `*_detail` plumbing in public `.cppm` surfaces, and high-cognitive-load routines that obscure invariants for maintainers. |
