# Mthread Examples

Self-contained C++23 module (`import std; import mthread;`) programs compiled with strict warnings (`-Werror` when `MTHREAD_WERROR=ON`) whenever `MTHREAD_BUILD_EXAMPLES=ON` (default for top-level builds).

## Catalog

| # | File | Target | Feature Gate(s) | Key APIs Demonstrated |
| :--- | :--- | :--- | :--- | :--- |
| 01 | [01_tasks_and_cancellation.cpp](01_tasks_and_cancellation.cpp) | `mthread_example_tasks` | Always | `mthread::spawn()`, `stop_token::sleep()`/`.check()`, single-consume `get()`/`get_in()`, move-only payloads, `stop_source::link()`, `stop_token::on_request_weak()`, `stop_hook` |
| 02 | [02_worker_pool.cpp](02_worker_pool.cpp) | `mthread_example_worker_pool` | Always | `worker_pool::create()`, `priority`, `post()`, `run_after()`, `run_at()`, `run_every()`, `in_worker()`, `scope()`, `close()`, `stop()` |
| 03 | [03_sync_primitives.cpp](03_sync_primitives.cpp) | `mthread_example_sync` | Always | `lock`, `guarded<T>`, `limit::create()`, `event`, `notify_on_stop()`, `rw_lock`, `latch`, `barrier`, `sharded_counter` |
| 04 | [04_producer_consumer_queue.cpp](04_producer_consumer_queue.cpp) | `mthread_example_queue` | Always | `thread_scope`, bounded `queue<T>::create()`, deadline-first `put_in()`/`get_in()`, `guarded<T>`, move-only jobs, drain-on-close |
| 05 | [05_manager_and_channels.cpp](05_manager_and_channels.cpp) | `mthread_example_manager` | `MTHREAD_ENABLE_MANAGER` | `spsc_queue`, `oneshot`, `watch`, `manager::create()`, `topology_policy::partition_cores`, `task_class` (`try_run`, `run_in` with `stop_token`), `run_blocking()`, `wait_idle()`, `shutdown_in()`, by-hand parity |
| 06 | [06_deterministic_sim.cpp](06_deterministic_sim.cpp) | `mthread_example_sim` | `MTHREAD_ENABLE_SIM` *(uses `MTHREAD_ENABLE_MANAGER`, `MTHREAD_ENABLE_CORO` if enabled)* | `sim_scheduler::create()`, `fault_policy`, deterministic replay traces, `sim_manager`, bounded `shutdown_in()`, `async_scope` teardown |
| 07 | [07_coroutines_and_scopes.cpp](07_coroutines_and_scopes.cpp) | `mthread_example_coro` | `MTHREAD_ENABLE_CORO` *(uses `MTHREAD_ENABLE_MANAGER` if enabled)* | `co_task<T>`, `sync_wait()`, `stream<T>`, `async_lock`, `async_limit`, `async_event`, `strand`, `transfer()`, `when_all()`, `when_any()`, `then()`, `co_await task<T>`, `manager::run(co_task<T>)`, `manager::async_scope()`, by-hand `make_task_pair()` parity |
| 08 | [08_memory_reclamation.cpp](08_memory_reclamation.cpp) | `mthread_example_memory` | `MTHREAD_ENABLE_MEMORY` | `slab_allocator::create()` (incl. remote cross-thread `deallocate()`), `ebr_domain::create()` (`pin`, `retire`, `try_reclaim`), `hazard_domain::create()` (`protect`, `retire`, `reclaim`) |

## Build & Run

```bash
cmake --preset dev
cmake --build --preset dev

./build/dev/examples/mthread_example_tasks
./build/dev/examples/mthread_example_worker_pool
./build/dev/examples/mthread_example_sync
./build/dev/examples/mthread_example_queue
./build/dev/examples/mthread_example_manager
./build/dev/examples/mthread_example_sim
./build/dev/examples/mthread_example_coro
./build/dev/examples/mthread_example_memory
```

All examples print concise status lines prefixed with `[NN]` via `std::println`, exit `0` on success, and run automatically under `python3 scripts/Verify.py --full`. Optional examples are omitted from CMake when their corresponding `MTHREAD_ENABLE_*` option is `OFF`.

See the repository [README](../README.md) and [roadmap](../plan/roadmap.md) for module details and upcoming examples.
