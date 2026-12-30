# Mthread

A C++23 modules-first (`import std;`) multithreading, cooperative cancellation, synchronization, and worker pool library built with CMake 4.5+ and Ninja.

## Status

Currently at **v0.5.2** (`VERSION` `0.5.2`, Wave 3 patch — intrusive `async_scope_state` refcounts for TSan, `clang-tidy` optional-access guard in `async_scope.cppm`, `main`/`dev` branch workflow with Repository Rulesets, and fast `dev` CI presets keeping all 16/16 checks on `main`; prior `v0.5.1` tagged at `c652990`, `v0.5.0` at `78738c3`) across **`mthread.core`**, **`mthread.sync`**, **`mthread.exec`**, **`mthread.memory`**, **`mthread.coro`**, **`mthread.sim`**, **`mthread.diag`**, **`mthread.manager`**, umbrella **`mthread`**, **`examples/`**, **`benchmarks/`**, and **`specs/`**.

### Implemented Modules

- **`mthread.core`** (`mthread::core`):
  - **Time (`:time`)**: `clock` (`std::chrono::steady_clock`), `duration` (`std::chrono::nanoseconds`), `time_point`, count-up `stopwatch`, and saturating absolute `deadline` (implicitly constructible from any `std::chrono::duration`, `remaining<Dur = duration>()`).
  - **Errors & Results (`:result`)**: 1-byte lock-free `mthread::error` (`code()`, `message()`, `operator==(error, errc)`), `errc` (`ok`, `timed_out`, `cancelled`, `closed`, `invalid_argument`, `misuse`, `resource_exhausted`, `would_block`), `result<T>` (`std::expected<T, error>`), `ok` / `fail` (`MTHREAD_REQUIRE` against `errc::ok` when `!consteval`), `std::formatter<errc>` / `std::formatter<error>`, `MTHREAD_CO_TRY` / `MTHREAD_CO_TRY_VOID`, and optional exception bridge (`error_exception`, `value_or_throw`, `error_from_current_exception` when `MTHREAD_NO_EXCEPTIONS=0`).
  - **Cooperative Cancellation (`:stop`)**: Copyable `stop_source` (`request_stop() -> bool`, `stop_requested()`, cycle-free `link(const stop_token&)`) and `stop_token` (`.requested()`, `.sleep(deadline)`, `.check()`, `.on_request()`, `.on_request_weak(weak_ptr<T>, fn(T&))`), plus movable RAII `stop_hook`.
  - **Hardware Layout (`:cache_line`)**: `cache_line_size` (64B / 128B Apple Silicon), aggregate `cache_aligned<T>` (`value`, `operator->`, `operator*`, `get()`), `cpu_pause()`, `cpu_yield()`, and `MTHREAD_ASSERT` / `MTHREAD_REQUIRE` (move-only 48B SBO `mthread::fn::unique_fn` lives in private support module `mthread.fn` and is not publicly re-exported).
- **`mthread.sync`** (`mthread::sync`):
  - **Lock (`:lock`)**: Move-only non-reentrant `lock` (`hold()`, `hold(stop_token)`, `hold_in(deadline, stop_token)`, `try_hold()`) + movable RAII `lock_guard`.
  - **Read-Write Lock (`:rw_lock`)**: Move-only writer-preferring `rw_lock` with full writer+reader re-entry tracking (`hold*`, `hold_shared*`, `try_hold*`) + movable RAII `write_guard` / `read_guard`.
  - **Guarded State (`:guarded`)**: Move-only `guarded<T>` (`with()`, `with(stop_token, fn)`, `with_in(deadline, fn, stop_token)`, `load()`, `store()`) with `result<U>` flattening and compile-time reference return rejection.
  - **Limit (`:limit`)**: Move-only counting semaphore `limit` (`limit(n)`, `limit::create(n)`, `hold()`, `hold(stop_token)`, `hold_in()`, `try_hold()`) + movable RAII `limit_guard`.
  - **Latch (`:latch`)**: Move-only single-use `latch` (`latch(n)`, `latch::create(n)`, atomic `count_down(n)`, `is_ready()`, `await()`, `await_in()`, `arrive_and_await()`, `arrive_and_await_in()`).
  - **Barrier (`:barrier`)**: Move-only reusable `barrier` (`barrier(n)`, `barrier::create(n)`, `arrive_and_drop()`, `arrive_and_await()`, `arrive_and_await_in()`).
  - **Sharded Counter (`:sharded_counter`)**: Move-only cache-aligned hardware-sized `sharded_counter` (`add(delta)`, `load()`, `take()`).
  - **Bounded Queue (`:queue`)**: Move-only bounded MPMC `queue<T>` (`queue(cap)`, `queue<T>::create(cap)`, `put()`, `put_in(deadline, value, tok)`, `get()`, `get_in()`, `close()`, `closed()`, `size()`, `capacity()`), leaving values untouched on failed `put` and supporting move-only / non-default-constructible types.
  - **Split Lock-Free Channels (`:spsc_queue`, `:oneshot`, `:watch`)**: Move-only `(sender, receiver)` pairs returned by `create(...)` where dropping either half closes the channel; `spsc_queue` and `oneshot` report `errc::would_block` vs `errc::closed` and share GenMC-verified state machines (`spsc_ring.hpp`, `oneshot_ctrl.hpp`); `watch_receiver` uses explicit `seen_version` lost-update protection.
  - **Event (`:event`)**: Move-only manual-reset `event` (`set()`, `reset()`, `is_set()`, `await()`, `await_in()` returning `result<void>`) and weak-reference `notify_on_stop(stop_token, event)`.
- **`mthread.exec`** (`mthread::exec`):
  - **Tasks (`:task`)**: `task_state` (`pending`, `running`, `completed`, `cancelled`, `failed`), `is_final()`, move-only `task<T>` (`state()`, `done()`, `cancel()`, single-consume `get()`, `get_in()`, `task<T>::failed(error)`), and `mthread::spawn(fn, args...)` with `stop_token` injection, `result<U>` unwrapping, `errc::resource_exhausted` on thread-start failure (even under `-fno-exceptions`), and RAII cancel-and-join on drop.
  - **Structured Scopes (`:scope`)**: `task_scope` (`run()`, `token()`, `cancel_all()`), non-cancelling shared handle `scoped_task<R>`, and `mthread::thread_scope(fn)` returning the first execution error.
  - **Worker Pool (`:worker_pool`)**: Move-only `worker_pool` (`worker_pool()`, `worker_pool(threads, pool_options)`, `worker_pool::create(threads, pool_options)`, `threads()`, `state()`, `in_worker()`, `run()`, `run_after()`, `run_at()`, `run_every()`, fire-and-forget `post()`, `scope()`, `close() -> result<void>`, `stop() -> result<void>`) backed by Chase-Lev work-stealing deques, 3-hop LIFO fast-slot with priority-aware spill, sharded priority injection lanes with lock-free empty-shard skipping and `100ms` / `250ms` aging, `eventcount` parking, `xoshiro128++` victim selection, and opt-in `affinity_policy` with `affinity_offset` / `affinity_count` (default `none`).
- **`mthread.memory`** (`mthread::memory`, enabled when `MTHREAD_ENABLE_MEMORY=ON`):
  - **Slab Allocator (`:slab`)**: Move-only `slab_allocator` for 64B–1024B size classes with thread-local freelists and lock-free MPSC remote-free inboxes.
  - **Epoch-Based Reclamation (`:ebr`)**: Move-only `ebr_domain` and RAII `ebr_guard` (3-epoch protocol, nested pins, off-lock deletion).
  - **Hazard Pointers (`:hazard_ptr`)**: Move-only `hazard_domain` and `hazard_guard<T>` (bounded-memory Michael 2004 protocol, off-lock deletion).
- **`mthread.sim`** (`mthread::sim`, enabled when `MTHREAD_ENABLE_SIM=ON`):
  - **Clock (`:clock`)**: Deterministic `sim_clock` anchored at `time_point{}` with zero wall-clock calls.
  - **Faults (`:faults`)**: Value-type `fault_policy` (delays, integer ppm drop/error injection, reorder window) and `validate_fault_policy()`.
  - **Scheduler (`:scheduler`)**: Move-only `sim_scheduler` (per-scheduler `splitmix64` + `xoshiro128++`, bit-identical `sim_trace_event` replay, `run*`/`post`/`step`/`step_now`/`run_until_idle`/`run_for`/`run_until`/`close`/`stop`, `in_task()`) and move-only single-consume `sim_task<T>`.
  - **Deterministic Manager (`:manager`, M3)**: Optional `sim_manager` and `sim_task_class` (compiled when `MTHREAD_ENABLE_SIM && MTHREAD_ENABLE_MANAGER`, without importing `mthread.manager`) mirroring `mthread::manager` over `sim_scheduler`.
- **`mthread.diag`** (`mthread::diag`, enabled when `MTHREAD_ENABLE_DIAG=ON`):
  - **Stacktrace (`:stacktrace`)**: `stack_frame` (`address`, `offset`, `symbol`, `module`), `stacktrace::is_supported()`, zero-alloc `stacktrace::capture_addresses()`, `stacktrace::capture(skip, max_depth)` with `std::stacktrace`, `_Unwind_Backtrace` + `dladdr()` + optional `__cxa_demangle`, `CaptureStackBackTrace`, or empty stub fallback.
  - **Formatters (`:formatters`)**: `std::formatter` specializations for `version_info`, `time_point`, `stop_token`, `task_state`, `pool_state`, `priority`, `stack_frame`, and `stacktrace`.
- **`mthread.coro`** (`mthread::coro`, enabled when `MTHREAD_ENABLE_CORO=ON`):
  - **Coroutines (`:co_task`, `:async_scope`, `:sync_wait`)**: Move-only lazy `co_task<T>` (symmetric transfer, `this_coro::stop_token()`, `MTHREAD_CO_TRY_VOID`, non-blocking `co_await task<T>`), drop-safe `coro_scheduler`, structured `async_scope` + `async_scope_ref`, and ASan-safe `sync_wait` / `sync_wait_in`.
  - **Async Sync & Channels (`:stream`, `:async_lock`, `:async_limit`, `:async_event`)**: Zero-alloc intrusive FIFO waiters with `stop_waiter` cancellation and drain-on-close `stream<T>`.
  - **Strands & Combinators (`:strand`, `:combinators`)**: Move-only `strand(worker_pool&)` / `strand::create(worker_pool&)` with cooperative budgeting and iterative inline drain on failed re-post, plus lazy `when_all`, `when_any`, `then`, and `transfer`.
- **`mthread.manager`** (`mthread::manager`, enabled when `MTHREAD_ENABLE_MANAGER=ON`):
  - Optional leaf policy layer (`:topology`, `:options`, `:tracking`, `:admission`, `:shutdown`, `:runtime`, plus `:coro` M4 when `MTHREAD_ENABLE_CORO=ON`) built solely on public modules (`worker_pool`, `guarded`, `event`, `limit`, `stop_source::link`, `make_task_pair`), providing `compute()`/`blocking()`/`token()` escape hatches, move-in pool adoption, tracked `run*`/`post`/`scope`, non-blocking `run_every`, `in_flight()`/`wait_idle*()`, `close()`/`stop()`/`shutdown_in(deadline)`, `topology_policy::partition_cores` (preserving explicit affinity), `run_blocking()`, `task_class` admission (with caller `stop_token` overloads and `close()` wake), and M4 `run([priority,] co_task<T>)`, `strand()`, and `async_scope()` (Join-Before-Stop; note `close()` waits on endless scopes, so servers should use `shutdown_in(deadline)`).
- **`mthread`** (`mthread::mthread`): Thin umbrella module re-exporting `mthread.core`, `mthread.sync`, `mthread.exec`, and enabled `mthread.memory`, `mthread.coro`, `mthread.sim`, `mthread.diag`, and `mthread.manager`.

## Requirements

- CMake 4.5 or newer
- Ninja or Ninja Multi-Config generator
- C++23 compiler with `import std;` support:
  - Clang 19.1+ (`libc++` or `libstdc++`)
  - GCC 15+ (Linux) / GCC 16+ (macOS)
  - MSVC 14.36+ (Visual Studio 17.6+)

## Quick Example

```cpp
import std;
import mthread;

using namespace std::chrono_literals;

int main() {
    mthread::deadline budget = 500ms;

    auto t = mthread::spawn(
        [](mthread::stop_token stop, int x) -> int {
            if (!stop.sleep(10ms)) {
                return 0;
            }
            return x * 2;
        },
        21);

    if (auto res = t.get_in(budget)) {
        std::println("Task result: {}", *res);
    } else {
        std::println(std::cerr, "Task failed: {}", res.error());
    }

    mthread::worker_pool pool{2};
    auto queued = pool.run(mthread::priority::high, [] { return 99; });
    std::println("Pool result: {}", queued.get_in(budget).value());
    (void)pool.close();
    return 0;
}
```

## Build, Test & Audit

```bash
# Dev (Debug + MTHREAD_WERROR=ON)
cmake --preset dev
cmake --build --preset dev
ctest --preset dev --output-on-failure

# Release, ASan+UBSan, and target-scoped -fno-exceptions -fno-rtti
cmake --preset release && cmake --build --preset release && ctest --preset release --output-on-failure
cmake --preset asan && cmake --build --preset asan && ctest --preset asan --output-on-failure
cmake --preset no-except && cmake --build --preset no-except && ctest --preset no-except --output-on-failure

# Shared libraries & diagnostics-disabled builds
cmake -B build/release-shared -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON -DMTHREAD_WERROR=ON
cmake --build build/release-shared && ctest --test-dir build/release-shared --output-on-failure

cmake -B build/no-diag -G Ninja -DMTHREAD_ENABLE_DIAG=OFF -DMTHREAD_WERROR=ON
cmake --build build/no-diag && ctest --test-dir build/no-diag --output-on-failure

# Optional modules (all default ON) can also be toggled independently:
#   -DMTHREAD_ENABLE_MEMORY=OFF  -DMTHREAD_ENABLE_CORO=OFF  -DMTHREAD_ENABLE_SIM=OFF  -DMTHREAD_ENABLE_MANAGER=OFF

# Run built examples (see examples/README.md for API coverage & feature gates)
./build/dev/examples/mthread_example_tasks
./build/dev/examples/mthread_example_worker_pool
./build/dev/examples/mthread_example_sync
./build/dev/examples/mthread_example_queue
./build/dev/examples/mthread_example_manager
./build/dev/examples/mthread_example_sim
./build/dev/examples/mthread_example_coro
./build/dev/examples/mthread_example_memory

# Verification & hygiene scripts (Python 3.10+, read-only by default)
python3 scripts/Verify.py --quick         # dev configure/build/test (logs in build/.verify-logs/)
python3 scripts/Verify.py --full          # full matrix, install staging & all examples
python3 scripts/Verify.py --status        # repo, build-dir, and toolchain summary
python3 scripts/CheckHygiene.py           # UTF-8/LF/newline/whitespace + clang-format (--fix available)
python3 scripts/CheckVersionSync.py       # verify VERSION matches docs and roadmap
python3 scripts/RunTidy.py --changed      # parallel clang-tidy with dev/no-except/bench/fuzz routing
python3 scripts/CheckCacheLines.py        # cache-line & .cppm module hygiene audit
python3 scripts/check_manager_imports.py  # Manual-Equivalence audit for manager & sim:manager
python3 scripts/RunModelCheck.py --status # TLC (specs/*.tla) & GenMC litmus runner
```

Top-level `dev` builds automatically maintain `build/compile_commands.json` as a symlink to `dev/compile_commands.json` for editor and LSP integration. Other presets leave it untouched unless `-DMTHREAD_UPDATE_COMPILE_COMMANDS=ON` is explicitly passed.

## Documentation

- [Release Roadmap (`v0.0.1` – `v1.0.0`)](plan/roadmap.md)
- [Architecture Blueprint](plan/architecture.md)
- [Implementation & Verification Guide](plan/implementation-guide.md)
- [Contributing Guide](CONTRIBUTING.md)
- [Changelog](CHANGELOG.md)
- [Security Policy](SECURITY.md)

## License

Licensed under the Apache License v2.0 with LLVM Exceptions. See [LICENSE](LICENSE).
