# Changelog

All notable changes to Mthread are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html). Releases prior to `v0.2.0` predate the `0.MINOR.0` feature / `0.MINOR.PATCH` bugfix policy in [plan/roadmap.md](plan/roadmap.md).

## [0.5.4] - 2027-01-01

Patch release **`v0.5.4`** (`VERSION` `0.5.4`): strictly non-breaking Wave 3 patch closing cross-module deadlocks, races, UAF-on-OOM, dangling-pointer UB, integer/signed overflows, TLS leaks, false-sharing hot paths, wrong-CV wakeups, dead internal exports, and quadratic `sim_scheduler` bottlenecks.

### Fixed
- **`core` / `time` / `fn` / `os` / `diag`:** destroy `stop_state` callbacks off-lock in `request_stop()` and `unregister_callback()`; convert `stop_state::requested` to `std::atomic<bool>` (lock-free `requested()`/`stop_requested()`); guard null `stop_waiter::callback` and skip empty callbacks; fix `saturating_duration()` integer overflow, dead branch, and false saturation (exact `__uint128_t` path + overflow-free portable fallback); fix `unique_fn` move-assign/reset re-entrancy and null function-pointer emptiness; switch `mthread_on_assert_fail()` from `std::cerr` to `std::fprintf(stderr, ...)`; spawn into temporary before `reset()` in `os_thread::start()` and guard self-join; unify Android/Linux `os/affinity.cpp` pragmas and remove dead `<numa.h>` / `-lnuma`; fix `stacktrace` `skip` saturation/truncation, `__cxa_demangle` throw leak, and `dli_saddr` offset check.
- **`memory` / `sync`:** eliminate `ebr_domain::retire()` and `hazard_domain::retire()` double allocation and immediate-delete UAF on OOM (single-alloc non-virtual nodes + reclaim-once + `MTHREAD_REQUIRE`); switch `slab_allocator`/`ebr_domain`/`hazard_domain::create()` to single-alloc `nothrow` intrusive refcounts and intrusive lists (no throwing `std::vector` growth under `-fno-exceptions`); prune expired TLS cache entries; remove dead `g_next_hp_domain_id`/`domain_id` and dead exports (`signal_event_state`, `reclaim_hp_nodes`); fix `retire_hp_node()` double-lock; add debug owner-thread `MTHREAD_ASSERT` on `ebr_guard`; switch `sharded_counter::state_` to `std::unique_ptr`; target only the relevant CV in `spsc_sync_state::notify_waiters()`; reject overflowing capacity in `spsc_queue::create()`, fix `approx_size()` wrap, and use `std::launder` on constructed slots; add `oneshot_ctrl::abort_put()` rollback on throwing `emplace()`; respect `waiting_writers` in `rw_lock::try_hold()`.
- **`exec`:** fix shutdown deadlock on enqueue rollback (`queued_count` 1→0 without `park_ec.notify(true)`); record `scope` error before releasing `t->mtx` in `finish_error()`; route repeating-task cancellation through off-lock `finish_error(errc::cancelled)` so `notify_done_waiters()` fires; drain `shards` when concurrent external `stop()` upgrades `close()`; fix `run_every` lvalue/rvalue trait mismatch and cv-stripped `is_result_v`; guard `chase_lev_deque` capacity doubling against overflow; guard `!is_final` in non-void `execute_task_body` and reset moved-from `s->value`; delegate `worker_pool::make_failed_task` to `task<T>::failed`; separate hot atomics from mutexes in `eventcount` and `injection_shard`; skip appending to `scope_state::tasks` once cancelled; remove dead `record_scope_error` export; avoid double `clock::now()` in `run_after` and 1-thread affinity skip.
- **`coro`:** capture `std::shared_ptr<strand_state>` in lazy `transfer(co_task<T>, strand&)` (dangling pointer UB fix); honor `dropped == true` in `hop_awaiter::thunk` and `strand_hop_awaiter::resume_node` (remove dead `caller` field); eliminate `timer_cell_thunk_arg` double allocation and propagate real scheduler errors instead of fake `errc::timed_out`; defer `try_make_timer_cell()` until contention is confirmed under `state->mtx`; register `stop_waiter` on `linked_stop.token()` and preserve non-cancelled task errors on race in `sync_wait_in()`; peek before signalling in `stream::try_put`/`try_get`; catch exceptions in `strand::post()` and eliminate unlock/relock in `strand_state::enqueue()`; notify `coro_timer` only when inserting a new earliest deadline.
- **`sim` / `manager`:** fail closed (`errc::misuse` / `errc::timed_out`) instead of silently returning `ok()` on stranded work in `sim_manager::{wait_idle_in,shutdown_in,pump_coro_work}` and propagate `sched_.close()`; link `root_stop` (and `repeating_stop`) in `sim_manager` non-coro wrappers and request `root_stop` before `stopping`/`close_stop`; fix signed-overflow UB in `sim_manager::run_in()`; upgrade `sim_scheduler_state` to min-heap timers, O(1) pending/repeating counters, dirty-bucket sort, and slim fire-and-forget `post`/`post_at` entries; fix `sim_task::failed` `MTHREAD_REQUIRE`, contiguous `next_trace_seq_`, `sim_rng::next_duration()` rejection sampling, validate-before-alloc, `sim_scheduler::stop()` self-call cancel, and skipping error injection on internal coro thunks; reuse `build_init_plan()` in `manager::create()`, check `repeating_stop` in `manager::run_every()`, and clamp `hardware_cpus >= 1` in `resolve_topology_options()`.

## [0.5.3] - 2026-12-31

Patch release **`v0.5.3`** (`VERSION` `0.5.3`): closes a `mthread.manager` `stop()`/admission cancellation race and stabilizes the M2 cancellation test. Non-breaking patch on top of `v0.5.2`.

### Fixed
- **Manager `stop()`/admission cancellation race (`mthread.manager:{admission,runtime}`):** unconditionally re-checked `cancelled > closed` after `limit::hold_in()` returns in `acquire_class_permit()`, and checked `caller_tok.requested() || state_->root_stop.stop_requested()` before `try_enter_submit()` in `admit_and_run()` (`f4f66e8`, PR #6). Permits freed concurrently with `stop()` / `close()` / caller cancellation are released immediately and report `errc::cancelled` / `errc::closed` instead of admitting a new task.
- **Stabilized M2 cancellation test (`tests/unit/test_manager.cpp`):** removed unused `hold2_release`, switched `hold2` to `deadline::never()`, and raised `waiter`'s `run_in` timeout from `500ms` to `5s` (PR #6).

## [0.5.2] - 2026-12-30

Patch release **`v0.5.2`** (`VERSION` `0.5.2`): switches `async_scope_state` to intrusive strong/weak refcounts for TSan, resolves the resulting `clang-tidy` warning in `async_scope.cppm`, adopts the `main` + `dev` branch workflow with GitHub Repository Rulesets, and streamlines `dev` CI to fast presets while keeping all 16/16 checks on `main`. Non-breaking patch on top of `v0.5.1`.

### Fixed
- **Intrusive refcounts for `async_scope_state` (`mthread.coro:async_scope`):** replaced `std::shared_ptr` / `std::weak_ptr` control block with intrusive `async_scope_ctrl` strong/weak refcounts to avoid `libc++` `__release_weak` TSan blind spots (`0cb96da`), matching `core::stop_state`.
- **`clang-tidy` optional-access guard (`mthread.coro:async_scope`):** added `MTHREAD_REQUIRE(ctrl_ != nullptr && ctrl_->payload.has_value());` in `scope_state_ptr::operator->()` (`3195367`, PR #2) to satisfy `bugprone-unchecked-optional-access` (`-warnings-as-errors`) across all 34 affected TUs.

### Changed
- **Branch workflow & rulesets:** migrated to `main` + `dev` + `feature/*` / `fix/*` / `docs/*` / `chore/*` workflow documented in `CONTRIBUTING.md` (PR #1), protected by active GitHub Repository Rulesets (`protect-main` and `protect-version-tags`).
- **Fast `dev` CI presets:** extended `ci-layout-audit.yml`, `ci-matrix.yml`, and `ci-model-check.yml` to run fast checks on `dev` (`hygiene-and-sync`, `layout-audit`, `Ubuntu Clang 21 (Debug)`, `TLC`, and `GenMC`), scoped `ci-sanitizers.yml`, `clang-tidy`, `GCC 16`, `Release Shared`, `macOS`, and `Windows` legs to `main`, and added `concurrency:` cancellation for stale PR/`dev` runs.

## [0.5.1] - 2026-12-29

Patch release **`v0.5.1`** (`VERSION` `0.5.1`): fixes coroutine timed-awaiter drop wakeups, non-throwing `timer_cell` allocation under `noexcept await_suspend`, and timed-out/dropped waiter-queue unlinking across `mthread.coro`. Non-breaking patch on top of `v0.5.0`.

### Fixed
- **Dropped timers wake stranded timed awaiters (`mthread.coro:co_task`):** `timer_cell_thunk` now fires `waiter_cancelled` when `dropped == true` (matching `start_thunk` and `strand_run_node`), preventing timed `await_in` / `hold_in` / `put_in` / `get_in` awaiters without an active `stop_token` from stranding during `worker_pool::stop()` or `sim_scheduler::stop()`.
- **Non-throwing `timer_cell` allocation (`mthread.coro:{co_task,async_event,async_lock,async_limit,stream}`):** replaced `std::make_shared<coro_detail::timer_cell>()` inside `noexcept await_suspend` with an intrusive-refcounted `timer_cell_ptr` allocated via `new (std::nothrow)` (`try_make_timer_cell()`). OOM now returns `errc::resource_exhausted` cleanly under both exception-enabled and `-fno-exceptions` builds instead of calling `std::terminate()` or aborting.
- **Waiter-queue unlink on timeout/drop/destroy (`mthread.coro:{async_event,async_lock,async_limit,stream}`):** tracked `maybe_queued` and unlinked `&waiter` under `state->mtx` on non-signalled `await_resume()` and in awaiter destructors (also disarming `waiter.cell->handle_addr`), fixing a use-after-free when a timed-out or destroyed awaiter's node remained linked during a subsequent `set()`/`unlock()`/`release()`/`put()`/`get()`/`close()`.
- **Rejected-submit drop-thunk contract (`mthread.coro:co_task`, `mthread.sim:scheduler`):** moved `coro_scheduler::from_pool()` and its private `drop_safe_thunk` guard into `src/mthread/coro/coro.cpp` (suppressing drop callbacks during rejected `post()`/`post_at()` calls; unused move-assignment deleted) and guarded `sim_coro_drop_thunk` via `drop_armed`, so returning an error never invokes `fn(arg, true)` and causes a double-resume/double-delete.
- **`manager::stop()` admission cancellation ordering (`mthread.manager:shutdown`):** requested `root_stop` before marking `lifecycle_phase::stopping` or requesting `close_stop`, so concurrent `acquire_class_permit()` callers report `errc::cancelled` rather than `errc::closed`.
- **Regression tests:** added dropped-timer (fake scheduler + `worker_pool::stop()` + rejected closed-pool submit) and timed-out/destroyed waiter unlink tests in `tests/unit/test_coro.cpp`, plus deterministic `nothrow` OOM checks across all 5 timed awaiters in `tests/unit/test_coro_alloc.cpp`.

## [0.5.0] - 2026-12-28

Wave 3 **`v0.5.0`** (`VERSION` `0.5.0`): adds **`mthread.coro`**, pre-M4 `mthread.manager`/`sim_manager` fixes, intrusive zero-allocation cancellation/task boundary hooks, **`mthread.manager:coro` (M4)**, the matching `sim_manager` M4 scope-teardown slice, `specs/async_scope_teardown.tla`, and `examples/07_coroutines_and_scopes.cpp`. Additive on top of `v0.4.0` (with tighter `partition_cores` behavior preserving explicit per-pool affinity).

### Added
- **Core & Exec boundary hooks (Decision `#21`):**
  - `mthread.core:stop`: intrusive zero-allocation `stop_waiter` (`callback`, `ctx`), `register_stop_waiter()` (returns `false` without synchronous callback if already requested), and `unregister_stop_waiter()` (reusing `stop_state::runner_thread`).
  - `mthread.exec:task`: intrusive `task_waiter` (`on_done`, `ctx`) with `running_waiter` / `waiter_runner_thread` synchronization, `task<T>::try_get()`, `task<T>::register_waiter()` / `unregister_waiter()`, non-blocking `task<T>::cancel_and_detach()`, and public non-virtual `task_completer<T>` / `make_task_pair<T>()` (first call wins; unfulfilled destructor resolves with `errc::cancelled`).
  - `mthread.exec:worker_pool` & `mthread.sim:scheduler`: additive `post(priority, ...)` and fire-and-forget `post_at(time_point, priority, ...)`.
- **`mthread.coro`** (`MTHREAD_CORO_API`, gated by `MTHREAD_ENABLE_CORO=ON`, re-exported by umbrella `mthread` and by `mthread.sim` when enabled):
  - `mthread.coro:co_task`: move-only lazy `co_task<T>` (`return_value(result<void>)` for `MTHREAD_CO_TRY_VOID`, symmetric transfer, `this_coro::stop_token()`, `-fno-exceptions` `operator new(std::size_t) noexcept` + `get_return_object_on_allocation_failure()`), drop-safe `coro_scheduler` (`void (*)(void*, bool dropped) noexcept` carrying `priority`), and non-blocking `operator co_await(task<T>&)` / `operator co_await(task<T>&&)` (early destroy calls `cancel_and_detach()`).
  - `mthread.coro:async_scope`: move-only `async_scope` + minimal opaque `async_scope_ref` (`expired()`, `is_idle()`, `close()`, `cancel_all()`, `cancel_and_wait()`, `wait_idle_in(deadline)`), `make_closed()`, `final_suspend` frame-destroy-before-decrement ordering, and `in_scheduler()` `errc::misuse` guards.
  - `mthread.coro:sync_wait`: `sync_wait()` / `sync_wait_in()` with `in_scheduler()` `errc::misuse` guard, completion-wins/cancel-beats-timeout rules, ASan-safe unwind wait, and lazy `coro_timer.cpp` (only for standalone `_in()` waits; `<= 24h` Bionic slice cap; Windows DLL-safe detach).
  - `mthread.coro:{stream,async_lock,async_limit,async_event}`: bounded drain-on-close `stream<T>`, move-only `async_lock` / `async_limit` / `async_event` with intrusive zero-alloc FIFO waiters and `stop_waiter` cancellation.
  - `mthread.coro:strand` (Decision `#6`): `strand(worker_pool&)` / `strand::create(worker_pool&)` / `strand(coro_scheduler)` with cooperative budgeting and iterative lock-free inline drain when re-posting fails (`errc::closed` / `errc::resource_exhausted`).
  - `mthread.coro:combinators` (Decision `#5`): lazy `co_task<...>` combinators `when_all`, `when_any`, `then`, and `transfer` (pre-allocated `stop_source` on `when_all`/`when_any` for zero-alloc execution after frame creation).
- **Manager M4 (`mthread.manager:coro`, gated by `MTHREAD_ENABLE_MANAGER && MTHREAD_ENABLE_CORO`, via `manager.cppm.in`) & `sim_manager` M4 slice:**
  - `run(co_task<T>)`, `run(priority, co_task<T>)` (returning `task<T>` / `sim_task<T>`, linking handle cancel + `root_stop` into ambient `this_coro::stop_token()`, tracked in `coro_runs` + `coro_idle`).
  - `strand()` and `async_scope()` (single-mutex linearizable `scope_registry`, amortized pruning, pre-closed on shutdown, excluded from `in_flight()`/`wait_idle*()`).
  - Join-Before-Stop teardown order across `close()`, `stop()`, and `shutdown_in()` (joining both live `async_scope`s and direct `coro_runs` before pool stop; deferring pool stop when `stop()` is called from a worker with live coroutine work; delegating `close()` to `stop()` after a deferred stop).
  - Caller `stop_token` overloads on class admission: `run(cls, tok, fn, args...)` and `run_in(d, cls, tok, fn, args...)` with `cancelled > closed > timed_out` precedence.
- **Verification & example:** added `specs/async_scope_teardown.tla` (registered in `scripts/RunModelCheck.py`), `tests/unit/test_manager_shared_scenarios.cpp`, `tests/unit/test_coro.cpp` (incl. 100k-deep chain), `tests/unit/test_coro_alloc.cpp` (0 heap allocs on non-timed contended handoffs & pipelines), `tests/sim/test_coro_fairness.cpp`, `examples/07_coroutines_and_scopes.cpp`, `no-coro` config in `scripts/Verify.py`, and extended `test_manager.cpp`, `test_manager_parity.cpp`, `test_layout.cpp`, `test_death.cpp`, `test_no_except_parity.cpp`, `test_sim_sweep.cpp`, and `compile_fail_cases.cpp`.

### Fixed
- `scripts/check_manager_imports.py`: now also audits `.cppm.in` templates (`src/mthread/manager/manager.cppm.in`, `src/mthread/sim/sim.cppm.in`).
- `mthread.manager:topology`: `topology_policy::partition_cores` now preserves explicit user affinity settings independently per pool instead of silently overwriting them.
- `mthread.manager` & `mthread.sim:manager`: added `close_stop` so graceful `close()` wakes submitters blocked in class admission with `errc::closed` (while `cancelled` beats `closed` and `timed_out`).
- `mthread.sim:manager`: aligned `wait_idle_in()` and `shutdown_in()` with Decision `#16` (no longer waits on escape-hatch `sched_.pending_count()` tasks) and reused `sim_detail::next_sim_manager_owner_id()`.
- `mthread.manager:runtime`: removed duplicate `resolved_compute_count()` / `resolve_topology_options()` evaluation in constructor initializer list.

## [0.4.0] - 2026-12-28

Wave 2 **`v0.4.0`** (`VERSION` `0.4.0`): adds deterministic simulation core **`mthread.sim`** (`v0.4.0-alpha.1` `clock`/`scheduler`, `v0.4.0-beta.1` `faults` + 10,000-seed sweep, and `v0.4.0-beta.2` **`sim_manager` M3**, decision `#17`). Strictly additive on top of `v0.3.0`.

### Added
- **`mthread.sim`** (`MTHREAD_SIM_API`, gated by `MTHREAD_ENABLE_SIM=ON`, re-exported by umbrella `mthread` when enabled):
  - `mthread.sim:clock`: deterministic `sim_clock` anchored at `time_point{}` (epoch zero) with saturating `advance()` / `advance_to()` and zero wall-clock calls.
  - `mthread.sim:faults`: value-type `fault_policy` (`min_delay`, `max_delay`, integer ppm `drop_rate_ppm` / `error_rate_ppm`, `injected_error`, `reorder_window`) and `validate_fault_policy()` with zero global state for cross-platform bit-identical replays.
  - `mthread.sim:scheduler`: move-only `sim_scheduler` (per-scheduler `splitmix64` + `xoshiro128++` PRNG, `sim_trace_event` recording, `run*`/`post`/`step`/`step_now`/`run_until_idle`/`run_for`/`run_until`/`close`/`stop`, `has_ready`/`next_timer_at`/`in_task`/`is_open`) and move-only single-consume `sim_task<T>` (`failed(error)`, `state()`, `done()`, `cancel()`, `try_get()`, `get()`).
  - `mthread.sim:manager` (**Manager M3**, Decision `#17`, compiled when `MTHREAD_ENABLE_SIM && MTHREAD_ENABLE_MANAGER`, without importing `mthread.manager`): `sim_manager` and copyable `sim_task_class` mirroring `mthread::manager` (`scheduler()`/`clock()`/`token()` escape hatches, `sim_scheduler` adoption, tracked `run*`/`post`, non-blocking `run_every`, deterministic virtual-clock `add_class`/`try_run`/`run`/`run_in`, `in_flight`/`wait_idle*`, and `close()`/`stop()`/`shutdown_in(duration)`).
- Verification & example: added `tests/unit/test_sim.cpp`, `tests/unit/test_sim_manager_parity.cpp`, `tests/sim/test_sim_sweep.cpp` (10,000-seed deterministic cancellation/fault/manager-shutdown sweep), `examples/06_deterministic_sim.cpp`, new death/compile-fail/`-fno-exceptions` parity cases, and extended `scripts/check_manager_imports.py` to audit `src/mthread/sim/manager.cppm`.

## [0.3.0] - 2026-12-28

Wave 1B **`v0.3.0`** (`VERSION` `0.3.0`): completes `v0.3.0-alpha.1` (API-ergonomics pass, decisions `#10`–`#14`), `v0.3.0-alpha.2` (public `mthread.memory`, decision `#9`), `v0.3.0-beta.1` (`errc::would_block` and split lock-free channels, decisions `#2`–`#4`), `v0.3.0-beta.2` (`mthread.manager` M1 core runtime, decisions `#15`, `#16`, `#18`, `#19`), and `v0.3.0-beta.3` (`mthread.manager` M2 blocking pool, additive `pool_options` topology, and `task_class` admission). Also carries post-`v0.2.0` CI/tooling/model-check improvements previously listed under `[Unreleased]`.

### Added
- **`mthread.memory`** (`MTHREAD_MEMORY_API`, gated by `MTHREAD_ENABLE_MEMORY=ON`, Decision `#9`):
  - `mthread.memory:slab`: move-only `slab_allocator` covering 64B–1024B size classes with thread-local freelists, lock-free MPSC remote-free inboxes, orphaned-arena exit safety, and `-fno-exceptions -fno-rtti` support.
  - `mthread.memory:ebr`: move-only `ebr_domain` and RAII `ebr_guard` implementing 3-epoch reclamation with monotonic epoch stamps, nested pins, orphan draining, and off-lock deletion.
  - `mthread.memory:hazard_ptr`: move-only `hazard_domain` and `hazard_guard<T>` implementing bounded-memory Michael (2004) hazard pointers with `seq_cst` fence handshake and off-lock deletion.
- **`mthread.core:result`**: added `errc::would_block` (`"would block"`, still 1-byte lock-free `error`, Decision `#2`).
- **`mthread.sync` split lock-free channels** (Decisions `#3`–`#4`):
  - `mthread.sync:spsc_queue`: move-only `(spsc_sender<T>, spsc_receiver<T>)` pair with exact capacity enforcement, move-only / non-default-constructible storage, drain-on-close, and private shared GenMC header `src/mthread/sync/spsc_ring.hpp`.
  - `mthread.sync:oneshot`: move-only `(oneshot_sender<T>, oneshot_receiver<T>)` pair with completion-wins-over-close state machine and private shared GenMC header `src/mthread/sync/oneshot_ctrl.hpp`.
  - `mthread.sync:watch`: move-only `(watch_sender<T>, watch_receiver<T>)` pair using explicit `seen_version` lost-update protection where updates win over close.
- **`mthread.exec`**: added `pool_options.{affinity_offset,affinity_count}` (and `os::set_current_thread_affinity(..., core_offset, core_count)`) for disjoint core-range pinning, plus additive `task<T>::failed(error)` factory.
- **`mthread.manager`** (`MTHREAD_MANAGER_API`, gated by `MTHREAD_ENABLE_MANAGER=ON`, Decisions `#15`, `#16`, `#18`, `#19`):
  - M1 (`options`, `tracking`, `shutdown`, `runtime`): optional leaf runtime policy layer built solely on public modules (`worker_pool`, `guarded`, `event`, `stop_source::link`, `deadline`), with `manager(worker_pool&&)` adoption, `compute()`/`token()` escape hatches, tracked `run*`/`post`/`scope`, non-blocking `run_every`, `in_flight()`/`wait_idle*()`, and `close()`/`stop()`/`shutdown_in(deadline)`.
  - M2 (`topology`, `admission`): optional blocking pool + `run_blocking()`, `topology_policy::partition_cores` (`resolve_topology_options()`), and copyable `task_class` concurrency-cap tokens (`add_class()`, `run()`, `run_in()`, `try_run()` returning `errc::would_block`, cross-manager/worker `errc::misuse`).
- Verification, scripts & examples: added `scripts/check_manager_imports.py` (wired into `ci-layout-audit.yml`), `tests/model_check/litmus_{spsc,oneshot}.cpp` (registered in `scripts/RunModelCheck.py`), `tests/unit/test_{memory,manager,manager_parity}.cpp`, `examples/05_manager_and_channels.cpp`, new death/compile-fail cases, and `-fno-exceptions -fno-rtti` parity coverage across all new APIs.
- `mthread.core:cache_line`: added `cache_aligned<T>::operator->()`, `operator*()` (`&`, `const&`, `&&`, `const&&`), and `get()` (`&`, `const&`) while keeping `T value{};` as sole data member (aggregate, standard-layout).
- `mthread.core:stop`: added cycle-free `stop_source::link(const stop_token& parent) const` (weak-pointer forwarding with expired-entry pruning, zero reference cycles, zero nested mutex locks) and `stop_token::on_request_weak(std::weak_ptr<T> owner, Fn&& fn) const -> stop_hook` requiring `std::is_nothrow_invocable_v<std::decay_t<Fn>&, T&>` (drops the temporary strong reference strictly after `fn` returns, with no stop mutex held).
- `mthread.sync:event`: added weak-reference `notify_on_stop(const stop_token& tok, event& ev) -> stop_hook` (reusing module-internal `sync::signal_event_state` so `mthread.core` stays acyclic).
- `mthread.exec:worker_pool`: added lock-free `[[nodiscard]] bool worker_pool::in_worker() const noexcept`.
- Tests: added `fail_errc_ok` and `fail_error_ok` death tests, `ignored_pool_stop` and `throwing_weak_stop_callback` compile-fail tests, `cache_aligned` constexpr/aggregate layout assertions, `stop_source::link` cycle/pruning tests, `on_request_weak` last-ref self-hook destruction tests, `notify_on_stop` tests, and `worker_pool::in_worker()` tests (with `-fno-exceptions -fno-rtti` parity coverage).
- `.github/actions/setup-toolchain/action.yml`: SHA-256-verified pinned CMake `4.5.2` and Ninja `1.13.2` composite action used across `ci-matrix.yml`, `ci-sanitizers.yml`, and `ci-layout-audit.yml`.
- `tests/install_consumer/`: standalone external consumer project testing `find_package(Mthread CONFIG REQUIRED)`, `import mthread;`, and exported `extern "C" mthread_on_assert_fail` across Linux, macOS, and Windows `Release Shared` CI builds.
- `tests/fuzz/`: LibFuzzer harnesses `fuzz_chase_lev.cpp` and `fuzz_queue.cpp` gated by `MTHREAD_BUILD_FUZZ=ON` (enabled in the `fuzz` preset) with a bounded `fuzz-smoke` job in `ci-sanitizers.yml`.
- `benchmarks/bench_latency_contention.cpp`: measures `worker_pool`/`event` wakeup `p50`/`p95`/`p99`/`p99.9` tail latency, oversubscription scheduling delay, and mixed producer-consumer `queue` contention.

### Changed
- **`v0.3.0-alpha.1` API ergonomics (decisions `#10`–`#14`):**
  - Renamed `mthread::run(fn, args...)` → `mthread::spawn(fn, args...)` (`mthread.exec:task`), keeping `worker_pool::run*` and `task_scope::run`.
  - Renamed `mthread::scope(fn)` → `mthread::thread_scope(fn)` (`mthread.exec:scope`), keeping `worker_pool::scope`.
  - Changed `void worker_pool::stop() noexcept` → `[[nodiscard]] result<void> worker_pool::stop() noexcept` (returns `ok()` non-blockingly on own worker; cancels+joins on external threads; no trailing `close()` needed).
  - Renamed `latch::try_await()` → `latch::is_ready()` (`mthread.sync:latch`).
  - Templatized `deadline::remaining()` → `template <typename Dur = duration> Dur remaining() const noexcept` (`mthread.core:time`, matching `stopwatch::elapsed<Dur>()`).
  - Added runtime `MTHREAD_REQUIRE` guards (guarded with `if !consteval`) rejecting `errc::ok` in `fail(errc)` and `fail(error)` (`mthread.core:result`).
  - Clarified doc comments on `stop_hook` destruction order, `stop_token::sleep(deadline) -> bool`, `rw_lock::try_hold_shared()`, `worker_pool::scope()`, `worker_pool::close()`, and `worker_pool::stop()`.
  - Updated `examples/01_tasks_and_cancellation.cpp`, `examples/04_producer_consumer_queue.cpp`, `tests/unit/test_update_example.cpp`, `tests/compile_fail/` (`ref_return_run` → `ref_return_spawn`), `README.md`, `AGENTS.md`, and `plan/`.
- CI workflows: dedicated parallel `clang-tidy` job in `ci-matrix.yml` invoking `scripts/RunTidy.py` directly across `dev`, `no-except`, `bench`, and `fuzz` (removing hardcoded file lists); fast PR-blocking `hygiene-and-sync` job in `ci-layout-audit.yml` pinned to `clang-format-21`; added `macOS Clang (Release Shared)` matrix entry.
- `include/mthread/macros.hpp` & `src/mthread/core/core.cpp`: trimmed speculative `MTHREAD_*_API` macros for unbuilt targets (retaining active targets only) and repeated `[[noreturn]] MTHREAD_CORE_API` on the `mthread_on_assert_fail` definition.
- `CMakeLists.txt` & `CMakePresets.json`: gated `mthread_compile_commands_symlink` behind `MTHREAD_UPDATE_COMPILE_COMMANDS` (default `OFF`, `ON` only in `dev`) so `build/compile_commands.json` stays pinned to `dev`.
- `tests/CMakeLists.txt`: hoisted `find_package(Threads REQUIRED)` once above all three `mthread_litmus_*` targets.
- `scripts/CheckHygiene.py`: added `.tla`, `.supp`, `.in`, `.sh`, `.gitattributes`, and `.gitignore` to mirror `.gitattributes`.
- `scripts/RunModelCheck.py`: switched GenMC invocation flag from `-std=c++20` to `-std=c++23` (verified green on GenMC `v0.19.0` in `ci-model-check.yml`).
- `.github/workflows/ci-model-check.yml`: fixed GenMC cache-hit failure (`ERROR: Tried to execute an unknown external function: pthread_create` caused by caching only `genmc-build/bin` without `include/genmc/runtime`) by installing GenMC into `${{ runner.temp }}/genmc-install` (`Release`), caching the full install prefix with `actions/cache@v5` under a new key (`-install-v1`), deleting `genmc-src` and `genmc-build` before running tests, asserting `include/genmc/runtime/pthread.h`, and bumping `GENMC_VERSION` to `v0.20.0` (matching comment/doc sync).
- GitHub Actions CI bring-up (all 4 workflows / 16 jobs green on `main` at `9c108fa`):
  - Upgraded `actions/checkout` `v4` → `v6` across all 4 workflows for native SHA-256 Git repository support; stripped Git Bash's leading `\` from `sha256sum` in `setup-toolchain/action.yml`.
  - Moved Ubuntu Clang CI jobs to Clang 21 (`apt.llvm.org`) + `libc++-21-dev` + `libclang-rt-21-dev` + `libunwind-21-dev`, switched `fuzz-smoke` and `clang-tidy`'s `fuzz` build to `libstdc++-15-dev` (matching Ubuntu's `libclang_rt.fuzzer`), moved Linux GCC CI to GCC 16 (`Release`), installed Homebrew LLVM on macOS, and added `ilammy/msvc-dev-cmd@v1` on Windows; passed `-DMTHREAD_BUILD_TESTS=OFF` on macOS, Windows, and GCC 16 until external `Dharmik-afk/Mtest` supports them (keeping shared `tests/install_consumer/` active on all 3 OSes).
  - `include/mthread/macros.hpp`, `src/mthread/{time/time,fn/unique_fn,mthread}.cpp{,m,.in}`: added `MTHREAD_TIME_API` / `MTHREAD_FN_API` and moved `time_abi_version()`, `fn_abi_version()`, and `umbrella_abi_version()` out of `module :private;` into separate `.cpp` units matching `core`/`sync`/`exec`/`diag` (generating `mthread_time.lib`/`mthread_fn.lib` on Windows shared builds and removing GCC 15's `module :private;` error).
  - `specs/chase_lev_deque.tla`: added missing `popB` to `UNCHANGED` in `OwnerPopReadTop` (both TLC specs now pass in CI).
  - `tests/model_check/*.cpp` & `src/mthread/exec/chase_lev.hpp`: used `<pthread.h>`, namespace-scope `ctx`, no-op `mc_yield()`, explicit slot init (no `@llvm.memset`/`__cxa_guard_acquire`/`sched_yield`), and bounded `chase_lev` (2 items × 2 thief attempts) under `MTHREAD_GENMC_SINGLE_SHOT`; set `GENMC_VERSION: "v0.19.0"` and `timeout-minutes: 10` in `ci-model-check.yml`.
  - `tests/unit/test_exec.cpp`: gated `owned_pool.reset()` behind a `posted` event to fix a real TSan race against `owned_pool->post()` returning.
  - `src/mthread/os/affinity.cpp`: scoped `-Wsign-conversion` suppression around glibc `CPU_ISSET`/`CPU_SET` macros on Linux.
  - `cmake/CompilerWarnings.cmake`: suppressed expected MSVC `/W4` warnings `C4251`, `C4275`, and `C4324`.
  - `.clang-tidy`: enabled `bugprone-unused-return-value.AllowCastToVoid: 'true'` for intentional `(void)` casts under `libstdc++-15`.
- `scripts/RunTidy.py`: skipped `install_consumer/` and routed `tests/fuzz/` to `build/fuzz`.
- Renamed `scripts/check_cache_lines.py` to `scripts/CheckCacheLines.py` (matching PascalCase script naming) and updated CI and documentation references.
- Documented `MSan` and Android/Bionic checks as local-only / not CI-verified in `cmake/Sanitizers.cmake`, `scripts/Verify.py`, `AGENTS.md`, and `plan/implementation-guide.md`.
- Replaced hardcoded `clang-tidy` file counts with dynamic `git ls-files` discovery rules in `AGENTS.md` and `plan/implementation-guide.md`.

### Upgrading from 0.2.0
Pre-1.0 breaking changes in `v0.3.0-alpha.1` (hard renames; no `[[deprecated]]` forwarders):
- **`mthread::run(...)` → `mthread::spawn(...)`:** Dedicated OS-thread launcher renamed (`worker_pool::run*` and `task_scope::run` are unchanged).
- **`mthread::scope(...)` → `mthread::thread_scope(...)`:** Dedicated OS-thread scope renamed (`worker_pool::scope` is unchanged).
- **`worker_pool::stop()` return type:** Now `[[nodiscard]] result<void> stop() noexcept`; handle or explicitly cast the returned `result<void>` (no trailing `close()` required).
- **`latch::try_await()` → `latch::is_ready()`:** Predicate renamed to match `event::is_set()`.
- **`deadline::remaining()`:** Now `template <typename Dur = duration> Dur remaining() const noexcept` (default call `d.remaining()` still returns `mthread::duration`).
- **`fail(errc::ok)` / `fail(error{})`:** Now terminates at runtime via `MTHREAD_REQUIRE` (use `ok()` for success).

## [0.2.0] - 2026-12-26

Wave 1A `v0.2.0` (`VERSION` `0.2.0`): includes `v0.2.0-alpha.1` (deadline-first `queue<T>::put_in` + `rw_lock`, `latch`, `barrier`, `sharded_counter`), `v0.2.0-beta.1` (work-stealing scheduler, thread affinity, `mthread.diag:stacktrace`, shared GenMC harnesses, TLA+ specs, and scaling benchmark), the private support module refactor (`b62a68b`), and release polish. Archived summary: [plan/archive/v0.2.0-release-summary.md](plan/archive/v0.2.0-release-summary.md).

> **Note:** `scripts/RunModelCheck.py` (runtime-generated TLC `.cfg` files, zero `.cfg` files committed) and `.github/workflows/ci-model-check.yml` are wired; first TLC and GenMC CI execution remains pending (no local `tla2tools.jar`/TLC or `genmc`, no git remote yet). Consumer API-ergonomics review items (decisions `#10`–`#14`) are deferred to `v0.3.0` (see [plan/roadmap.md](plan/roadmap.md)).

### Added
- Modular internal refactor: extracted cross-module internals into flat, non-re-exported support modules `mthread.time`, `mthread.fn`, `mthread.wait`, and `mthread.os`; removed `export` from single-module internals via C++23 module linkage (`[module.reach]`); switched umbrella `mthread` to a single-TU `module :private;` fragment (dropping `src/mthread/mthread.cpp`); replaced `core::detail::on_assert_fail` with `extern "C" mthread_on_assert_fail`; moved ABI anchors to `mthread::abi`; removed `detail_*` filenames and placed GenMC headers at `src/mthread/exec/{chase_lev,eventcount}.hpp`; added 6 negative compile-fail encapsulation tests.
- `mthread.exec`: Chase-Lev work-stealing deque (`src/mthread/exec/chase_lev.hpp`, Lê et al. 2013 `seq_cst` fence in `pop()`, overflow-guarded growth), 3-hop LIFO fast-slot (capped at 3 consecutive pops, priority-aware spill), sharded priority injection lanes with lock-free empty-shard skipping, batched timer promotion, and `100ms` / `250ms` aging, 3-stage spin/yield/park two-phase `eventcount` (`src/mthread/exec/eventcount.hpp`, `<= 24h` Android Bionic park cap), `xoshiro128++` victim selection, opt-in `pool_options{.affinity = affinity_policy::round_robin}` (default `none`), and GMF-quarantined `os/affinity.cpp` (best-effort `sched_setaffinity(gettid(), ...)` on Android, `pthread_setaffinity_np` on Linux, `SetThreadGroupAffinity` on Windows).
- `mthread.diag:stacktrace` + GMF-quarantined `diag/stacktrace.cpp`: `stack_frame` (with `module`), `stacktrace::is_supported()`, zero-alloc `stacktrace::capture_addresses()`, `[[gnu::noinline]]` `stacktrace::capture(skip, max_depth)`, and `std::formatter<stack_frame>` / `std::formatter<stacktrace>` (no trailing newline), using `std::stacktrace` when available, `_Unwind_Backtrace` (`<unwind.h>`) + `dladdr()` (`<dlfcn.h>`) + optional `abi::__cxa_demangle` on Android API 24+/Linux/macOS, `CaptureStackBackTrace` on Windows, or empty stub fallback.
- `cmake/PlatformBackends.cmake` probes `MTHREAD_HAS_UNWIND_BACKTRACE`, `MTHREAD_HAS_DLADDR`, `MTHREAD_HAS_CXXABI`, and `MTHREAD_HAS_CAPTURE_STACK_BACK_TRACE`; `cmake/FeatureOptions.cmake` passes `-funwind-tables` under `MTHREAD_NO_EXCEPTIONS=ON` only when `MTHREAD_ENABLE_DIAG` and `MTHREAD_HAS_UNWIND_BACKTRACE` are active without `std::stacktrace`.
- `scripts/RunModelCheck.py` (runtime-generated TLC configs with CLI flags `--max-items`, `--max-thieves`, `--genmc-unroll`, `--dry-run`, `--status`), `.github/workflows/ci-model-check.yml`, and CMake `PRIVATE` header visibility for `src/mthread/exec/{chase_lev,eventcount}.hpp` (replacing `exec/internal/` and `::internal` / `MTHREAD_DETAIL_*`).
- `specs/{chase_lev_deque,eventcount}.tla` (with split-step Chase-Lev owner/thief transitions), shared-header weak-memory litmus tests (`tests/model_check/litmus_{chase_lev,eventcount,eventcount_multi}.cpp`), and multi-workload `benchmarks/bench_pool_scaling.cpp` (`MTHREAD_BUILD_BENCHMARKS=ON`).
- `mthread.sync:rw_lock`: move-only writer-preferring `rw_lock` with `read_guard` and `write_guard`, inline 8-reader fast storage with overflow vector, full writer+reader owner tracking (`MTHREAD_REQUIRE` on `hold()` / `hold_shared()` self-re-entry, `errc::misuse` on fallible overloads, `std::nullopt` on `try_hold()` / `try_hold_shared()`), and cross-thread `read_guard` release support (acquiring thread remains owner until release).
- `mthread.sync:latch`: move-only single-use `latch` (`latch(expected)`, `latch::create(expected)`, atomic CAS `count_down(n)` fast-path taking mutex only on zero transition, `try_await()`, `await()`, `await_in()`, `arrive_and_await()`, `arrive_and_await_in()`).
- `mthread.sync:barrier`: move-only reusable multi-phase `barrier` (`barrier(expected)`, `barrier::create(expected)`, `arrive_and_drop()`, `arrive_and_await()`, `arrive_and_await_in()`) with arrival-count restoration on timeout or cancellation.
- `mthread.sync:sharded_counter`: move-only hardware-concurrency-sized power-of-two (4..64) `cache_aligned<std::atomic<std::int64_t>>` counter (`add(delta)`, `load()`, `take()` sum-and-reset flush helper).
- Expanded unit, layout, death, `-fno-exceptions` parity, and compile-fail tests covering deadline-first `put_in` and all four new `mthread.sync` primitives.

### Changed
- Renamed `queue<T>::put_in(value, d, tok)` to `queue<T>::put_in(d, value, tok)` (decision #1) so all bounded `_in` verbs take `deadline` first. Updated `examples/04_producer_consumer_queue.cpp`, `tests/unit/test_sync.cpp`, `tests/unit/test_update_example.cpp`, and `tests/unit/test_no_except_parity.cpp`.
- Marked `worker_pool::close()` `[[nodiscard]]`, removed redundant `hook.remove()` in `examples/01_tasks_and_cancellation.cpp`, normalized `examples/02_worker_pool.cpp` and `examples/03_sync_primitives.cpp` checks, archived `plan/archive/v0.2.0-release-summary.md`, and synced stale `b62a68b` module references across `README.md`, `AGENTS.md`, `CONTRIBUTING.md`, and `plan/roadmap.md`.

### Upgrading from 0.1.1
Breaking change in `v0.2.0` (additional API-ergonomics renames under review are deferred to `v0.3.0`):
- **`queue<T>::put_in` parameter order:** Replace `q.put_in(value, deadline, tok)` with `q.put_in(deadline, value, tok)` (both `T&&` and `const T&` overloads).

## [0.1.1] - 2026-12-24

Official `v0.1.1` release (`VERSION` `0.1.1`, code release commit `114b75d` on 2026-12-24; annotated tag `v0.1.1` at `2232090` on 2026-12-25 including verification scripts and docs) unifying the public API across `mthread.core`, `mthread.sync`, `mthread.exec`, `mthread.diag`, tests, and examples, with consumer packaging and scheduler fixes.

### Added
- `mthread.core:time`: `deadline` (implicit from any `std::chrono::duration`, shareable across calls, saturating) and count-up `stopwatch`.
- `mthread.core:result`: `errc::resource_exhausted`, `operator==(error, errc)`, `error::code()`, and `std::formatter<errc>` / `std::formatter<error>` moved from `mthread.diag`.
- `include/mthread/macros.hpp`: always-on `MTHREAD_REQUIRE(expr)` contract check active in all build modes (`NDEBUG` included).
- `mthread.sync:guarded`: move-only `guarded<T>` (`with()`, `with(stop_token, fn)`, `with_in(deadline, fn, stop_token)`, `load()`, `store()`) with `result<U>` flattening and reference-return rejection.
- `mthread.sync`: `try_hold()` on `lock` and `limit`; `T::create(...)` factories on `limit` and `queue<T>`; `queue::{closed(), size(), capacity()}`; `event::is_set()`; `await()` / `await_in()` returning `result<void>`.
- `mthread.exec:scope`: `task_scope` (`run()`, `token()`, `cancel_all()`), `scoped_task<R>` (safe post-scope inspection), `mthread::scope`, and `worker_pool::scope`.
- `mthread.exec`: `worker_pool::create()`, `threads()`, `post()`, `task::done()`, GMF-quarantined OS thread launcher (`pthread_create` / `_beginthreadex`) reporting `errc::resource_exhausted` even under `-fno-exceptions`, and spawn-failure injection test seam.
- Verification suites: `tests/unit/test_death.cpp` + `tests/unit/run_death_test.cmake` (always-on `MTHREAD_REQUIRE` termination checks), `tests/unit/test_update_example.cpp`, stop-vs-wait stress test, and expanded compile-fail tests.

### Changed
- Standardized blocking methods across `mthread.sync` and `mthread.exec` on plain verb (unbounded wait + optional `stop_token`), `_in(deadline, stop_token = {})`, and `try_*` (non-blocking) with completion-wins and cancellation-beats-timeout rules.
- Converted `lock`, `limit`, `queue<T>`, `event`, `guarded<T>`, `worker_pool`, and `task<T>` into move-only handles with non-`const` mutating methods and `MTHREAD_REQUIRE` checks on moved-from access, `limit(0)`, `queue(0)`, and `lock::hold()` / `guarded::with()` re-entry.
- Updated `task_state` to `{pending, running, completed, cancelled, failed}`, `task::get()` / `get_in()` to single-consume, `~task()` to cancel unstarted `pending` tasks immediately without waiting on pool queues, `mthread::run` / `pool.run*` to accept plain return types while unwrapping `result<U>` (preserving `std::expected<T, E>`), and `worker_pool::run*` to return pre-failed `task` objects on closed/exhausted pools or negative `run_every` intervals.
- Updated `stop_source::request_stop()` to return `bool`, `stop_source::requested()` to `stop_requested()`, `stop_token::sleep()` to take `deadline`, and `worker_pool::stop()` to return `void` and safely initiate stopping from pool worker threads without joining.
- Updated `examples/01`–`04`, `README.md`, `plan/`, and `AGENTS.md`.
- Updated `worker_pool::run_every()` to wait one `interval` before its first tick via the scheduled min-heap (preserving immediate execution when `interval <= 0`).

### Fixed
- `cmake/MthreadConfig.cmake.in`: added `if(NOT WIN32) find_dependency(Threads) endif()` so downstream `find_package(Mthread CONFIG REQUIRED)` consumers resolve `Threads::Threads` transitively without manual `find_package(Threads REQUIRED)`.

### Removed
- `wait_options`, `core::detail::wait_with_options()`, `stop_source::requested()`, `stop_token::sleep(duration)` template, public `error::code` field.
- `make_lock()`, `make_limit()`, `make_queue()`, `make_event()`, `mthread::workers()`, `event::wait() -> result<bool>`.
- Copyable `task<T>`, repeatable `task::wait()`, `task::stop()`, and `std::formatter<errc>` / `std::formatter<error>` from `mthread.diag:formatters`.

### Upgrading from 0.1.0
Pre-1.0 breaking change with no deprecated aliases:
- **Factories → constructors / `create()`**: Replace `make_lock()`, `make_event()`, `make_limit(n)`, `make_queue<T>(n)`, and `mthread::workers(n)` with `lock{}`, `event{}`, `limit(n)` / `limit::create(n)`, `queue<T>(n)` / `queue<T>::create(n)`, and `worker_pool(n)` / `worker_pool::create(n)`.
- **Waits & timeouts**: Replace `wait_options{.timeout = d, .stop = tok}` with plain verbs (`hold()`, `get()`, `put(v)`, `await()`) taking an optional trailing `stop_token`, `_in(deadline, tok)` for bounded waits, and `try_hold()` for non-blocking attempts.
- **Events & tasks**: `event::wait(opts) -> result<bool>` is now `await()` / `await_in()` returning `result<void>`. `task<T>` is now move-only with single-consume `get()` / `get_in()` (replacing `wait()`), and `worker_pool::run*()` returns `task<R>` directly (failures surface via `get()`).
- **Stop & errors**: `stop_source::requested()` is now `stop_requested()`, `request_stop()` returns `bool`, `error::code` is now `error::code()`, and `std::formatter<errc>` / `std::formatter<error>` moved from `mthread.diag` to `mthread.core`.
- **Full table**: See Section 6 of [plan/archive/v0.1.1-api-update.md](plan/archive/v0.1.1-api-update.md).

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
