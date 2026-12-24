# Mthread Public API Update

Status: **implemented in `v0.1.1-beta`**, replacing the public surface of `v0.1.0`.
Scope: `mthread.core`, `mthread.sync`, `mthread.exec` (and the formatter split with `mthread.diag`).
Non-goals: new subsystems (`mthread.memory`, `mthread.coro`, `mthread.sim`, `mthread.io`, `mthread.par`), scheduler internals, lock-free deques.

---

## 1. Why this update

`v0.1.0` works, but a reader has to learn too many shapes:

- Every waiting call takes a `wait_options` bag (`timeout`, `stop`), and `event::wait` returns `bool` while everything else returns `result`.
- Objects are created through free functions (`make_lock`, `make_limit`, `make_queue<T>`, `make_event`, `workers`), and `worker_pool::run` returns `result<task<T>>`, so every call site unwraps twice.
- Lambdas must return `result<T>` to be useful, so business logic is full of `mthread::ok` / `mthread::fail`.
- Timeouts are per call, so a pipeline with an overall budget has to do its own arithmetic.

This update gives the library one vocabulary:

1. **One name per intent.** Plain verb = wait as long as needed. `_in(...)` = wait with a limit. `try_...` = never wait.
2. **One time type for limits.** `deadline` (implicit from any `std::chrono::duration`) replaces `wait_options.timeout`, and one `deadline` can be shared by many calls.
3. **Two error layers that never mix.** `mthread::error` describes the machinery. Your own error types stay yours.
4. **Direct construction.** `lock`, `limit`, `queue<T>`, `event`, `worker_pool` are ordinary constructors. `T::create(...)` is for untrusted runtime input.
5. **Structured concurrency that reports.** Scopes return a `result<void>` and give you readable handles instead of fire-and-forget.

---

## 2. Cheat sheet

### 2.1 Which call do I make?

| I want to... | Call |
| :--- | :--- |
| wait as long as it takes | `get()`, `put(v)`, `await()`, `hold()` |
| wait, but stay cancellable | pass a `stop_token`: `get(tok)`, `hold(tok)`, `await(tok)` |
| give up after a time | `get_in(500ms)`, `hold_in(2s)` |
| give up at a shared point in time | `get_in(budget)` where `budget` is a `deadline` |
| never block | `try_hold()`, or `_in(0ms)` |
| create from untrusted input | `limit::create(n)`, `queue<T>::create(n)`, `worker_pool::create(n)` |
| start background work, keep the result | `pool.run(fn)` → `task<R>` |
| start background work, ignore the result | `pool.post(fn)` → `result<void>` |
| start work that must finish before I continue | `mthread::scope(...)` / `pool.scope(...)` |

### 2.2 Naming rules

- Methods without `_in` never time out. Methods with `_in` take a `deadline` and may return `errc::timed_out`.
- Every blocking method also accepts a trailing `stop_token` (default: never stops), so cancellation is always opt-in and always last.
- Infallible calls return their value directly (`lock::hold()`). Fallible calls return `result<...>`.
- `try_` means "do not wait". `create` means "validate and tell me if it failed".
- Types and functions are `small_snake_case`, as in the rest of the repository.

### 2.3 Complete public surface at a glance

| Module | Public names |
| :--- | :--- |
| `mthread.core` | `errc`, `error`, `result<T>`, `ok`, `fail`, `clock`, `duration`, `time_point`, `deadline`, `stopwatch`, `stop_source`, `stop_token`, `stop_hook` |
| `mthread.sync` | `lock`, `lock_guard`, `guarded<T>`, `limit`, `limit_guard`, `queue<T>`, `event` |
| `mthread.exec` | `task<T>`, `task_state`, `run`, `priority`, `worker_pool`, `pool_state`, `task_scope`, `scoped_task<T>`, `scope` |
| `mthread.diag` (optional) | formatters for `version_info`, `time_point`, `stop_token`, `task_state`, `pool_state`, `priority` |

---

## 3. API reference

All signatures are declarations only. Bodies follow repository rules: `import std;`, explicit `inline` for in-class non-template members in `.cppm`, no anonymous namespaces, exported ABI symbol per `.cpp` target.

### 3.1 `mthread.core`

#### Errors and results (`:result`)

```cpp
enum class errc : std::uint8_t {
    ok,
    timed_out,           // a deadline passed
    cancelled,           // a stop_token fired, or a task was cancelled
    closed,              // queue or pool no longer accepts or delivers
    invalid_argument,    // create() rejected an input
    misuse,              // detectable API misuse (re-entry, self-wait, second get)
    resource_exhausted,  // NEW: the OS refused to start a thread or allocate
};

class [[nodiscard]] error {              // still 1 byte and lock-free (layout test)
public:
    errc code() const noexcept;
    std::string_view message() const noexcept;
    friend bool operator==(error, errc) noexcept;   // NEW: if (e == errc::closed)
};

template <class T>
using result = std::expected<T, error>;

// Kept: mthread::ok(value), mthread::fail(errc), MTHREAD_CO_TRY, MTHREAD_CO_TRY_VOID,
// and (when exceptions are enabled) error_exception, value_or_throw,
// error_from_current_exception.
```

- `std::formatter<errc>` and `std::formatter<error>` move from `mthread.diag:formatters` into `mthread.core:result`. Printing an error should never require the optional module.
- `error::code` public field from `v0.1.0` becomes a private member exposed via `error::code() const noexcept`.
- `diag` keeps the formatters for everything else.

#### Time (`:time`)

```cpp
using clock      = std::chrono::steady_clock;
using duration   = std::chrono::nanoseconds;
using time_point = clock::time_point;

class stopwatch {                            // measures; never limits
public:
    stopwatch() noexcept;                    // starts now
    template <class Dur = duration>
    Dur elapsed() const noexcept;
    void reset() noexcept;
};

class deadline {                             // limits; never measures
public:
    deadline() noexcept;                     // never expires
    template <class Rep, class Period>
    deadline(std::chrono::duration<Rep, Period> d) noexcept;   // implicit: "d from now"
    static deadline at(time_point t) noexcept;
    static deadline never() noexcept;

    bool expired() const noexcept;
    duration remaining() const noexcept;     // 0 once expired, duration::max() if never
    time_point when() const noexcept;
};
```

Removed: the countdown mode of `stopwatch`, `stopwatch::remaining()`, and the free function `sleep_for` (use `std::this_thread::sleep_for`, or `stop_token::sleep` when it must be cancellable).

Behavior:

- A `deadline` built from a duration is fixed at construction, so `get_in(2s)` means "2 seconds from this call", while `deadline budget = 2s;` shared across many calls means "2 seconds from here, for all of them".
- Durations saturate. A huge duration becomes "never", and a zero or negative duration is already expired. No overflow, no `pthread_cond_timedwait` `EINVAL` on Bionic (the existing 24h slicing stays).
- All time is `steady_clock`. Wall-clock changes never affect waits.
- Unitless numbers do not compile (`get_in(10)` is rejected), keeping the existing compile-fail case.

#### Cooperative cancellation (`:stop`)

```cpp
class stop_token {                           // copyable; default-constructed never stops
public:
    bool requested() const noexcept;
    result<void> check() const noexcept;     // errc::cancelled when requested
    bool sleep(deadline d) const noexcept;   // false if stopped before d expired
    template <class Fn>                      // Fn: void() noexcept
    stop_hook on_request(Fn&& fn) const;
};

class stop_source {
public:
    stop_source();
    stop_token token() const noexcept;
    bool request_stop() noexcept;            // true for the call that flipped the state
    bool stop_requested() const noexcept;
};

class [[nodiscard]] stop_hook;               // movable RAII unregister
```

Changes:

- `sleep(duration)` and `sleep(stopwatch)` collapse into one `sleep(deadline)`. `stop.sleep(10ms)` still reads the same.
- `stop_source::request_stop()` returns `bool` (true only for the call that flipped the state), and `stop_source::requested()` is renamed to `stop_source::stop_requested()`.
- `on_request` becomes a template. The public signature no longer exposes `core::detail::unique_fn`; the callable is stored internally.
- `wait_options` and `core::detail::wait_with_options()` are deleted. The internal wait helper takes a `deadline` and a `stop_token`.
- Unchanged: callbacks run on the thread that requests stop, serialized, unregistering a hook is safe from inside another hook, and callbacks must be `noexcept` (existing `throwing_stop_callback` compile-fail case).

---

### 3.2 `mthread.sync`

Every primitive is a **move-only** handle to shared state. Moving one that other threads are using is a contract violation, and using a moved-from handle (other than destruction or move-assignment-to) terminates via `MTHREAD_REQUIRE`. Mutating methods are non-`const` (capturing a handle by value requires a `mutable` lambda if moved or mutated). All blocking calls follow the rules in section 2.2 and section 4.1.

#### `lock` and `guarded<T>` (`:lock`, `:guarded`)

```cpp
class [[nodiscard]] lock_guard;              // movable RAII

class lock {                                 // non-reentrant mutex
public:
    lock();

    [[nodiscard]] lock_guard hold();                         // blocks; infallible
    [[nodiscard]] result<lock_guard> hold(stop_token st);    // blocks, cancellable
    [[nodiscard]] result<lock_guard> hold_in(deadline d, stop_token st = {});
    [[nodiscard]] std::optional<lock_guard> try_hold();      // never blocks
};

template <class T>
class guarded {                              // a T that can only be touched under its lock
public:
    template <class... Args>
    explicit guarded(Args&&... args);

    template <class Fn> auto with(Fn&& fn);                  // value or void, never a reference
    template <class Fn> auto with(stop_token st, Fn&& fn) -> result</* R */>;
    template <class Fn> auto with_in(deadline d, Fn&& fn, stop_token st = {}) -> result</* R */>;

    T load() const requires std::copy_constructible<T>;      // replaces copy()
    void store(T value);
};
```

Behavior:

- `lock::hold()` is infallible. Re-entry on the same thread is a **contract violation** and terminates through the library assert hook, in every build mode (the check is one thread-id compare). The fallible overloads report the same mistake as `errc::misuse` instead.
- `hold()` cannot be interrupted. A task that must stop promptly when `pool.stop()` is called uses `hold(token)` or `hold_in(...)`.
- `guarded::with` calls `fn(T&)` under the lock and returns its result **by value**. A callable that returns a reference is rejected with `static_assert`, because the reference would outlive the lock.
- If `fn` returns `mthread::result<U>`, `with(token, ...)` and `with_in(...)` return `result<U>` (flattened, see section 4.2). Otherwise `result<R>`; `void` gives `result<void>`.
- `fn` must not call back into the same `guarded` (that is the re-entry misuse above).

#### `limit` (`:limit`)

```cpp
class [[nodiscard]] limit_guard;             // movable RAII; releases the slot

class limit {                                // counting semaphore
public:
    explicit limit(std::size_t slots);                       // asserts slots > 0
    static result<limit> create(std::size_t slots);          // invalid_argument if 0

    [[nodiscard]] limit_guard hold();
    [[nodiscard]] result<limit_guard> hold(stop_token st);
    [[nodiscard]] result<limit_guard> hold_in(deadline d, stop_token st = {});
    [[nodiscard]] std::optional<limit_guard> try_hold();
};
```

#### `queue<T>` (`:queue`)

```cpp
template <class T>
class queue {                                // bounded MPMC
public:
    explicit queue(std::size_t capacity);                    // asserts capacity > 0
    static result<queue<T>> create(std::size_t capacity);    // invalid_argument if 0

    result<void> put(T&& value, stop_token st = {});
    result<void> put(const T& value, stop_token st = {});    // only if copyable
    result<void> put_in(T&& value, deadline d, stop_token st = {});
    result<void> put_in(const T& value, deadline d, stop_token st = {});

    result<T> get(stop_token st = {});
    result<T> get_in(deadline d, stop_token st = {});

    void close() noexcept;
    bool closed() const noexcept;
    std::size_t size() const noexcept;       // approximate under concurrency
    std::size_t capacity() const noexcept;
};
```

Behavior:

- `put(T&&)` moves from `value` **only on success**. On `timed_out`, `cancelled` or `closed` the caller's object is untouched and can be retried or logged. (v0.1.0-style by-value `put(T)` would consume it either way.)
- `close()` is idempotent. After it, `put*` returns `closed`. `get*` keeps delivering the items already queued and returns `closed` only once the queue is empty. Blocked producers and consumers wake immediately.
- A consumer loop therefore distinguishes "finished" from "gave up": `errc::closed` means drained, `timed_out` / `cancelled` mean stopped early.
- Move-only and non-default-constructible `T` stay supported.

#### `event` (`:event`)

```cpp
class event {                                // manual-reset
public:
    event();
    void set() noexcept;                     // wakes all current and future waiters
    void reset() noexcept;
    bool is_set() const noexcept;

    result<void> await(stop_token st = {});
    result<void> await_in(deadline d, stop_token st = {});
};
```

`event::wait` returning `bool` is gone: `await` returns `result<void>` like every other blocking call, so a timeout and a cancellation are distinguishable.

---

### 3.3 `mthread.exec`

#### Tasks and `run` (`:task`)

```cpp
enum class task_state : std::uint8_t { pending, running, completed, cancelled, failed };
bool is_final(task_state) noexcept;          // kept

template <class T>
class [[nodiscard]] task {                   // move-only; ignoring one is a compile error
public:
    task_state state() const noexcept;
    bool done() const noexcept;              // NEW: is_final(state())
    void cancel() noexcept;                  // request stop; does not wait

    result<T> get(stop_token st = {});
    result<T> get_in(deadline d, stop_token st = {});

    ~task();                                 // cancel(), then join
};

// Standalone: runs on its own dedicated thread.
template <class Fn, class... Args>
auto run(Fn&& fn, Args&&... args) -> task</* R, see 4.2 */>;
```

Rules for `run`:

- If `fn` can be called as `fn(stop_token, args...)`, the task's token is injected as the first argument. Otherwise it is called as `fn(args...)`.
- Arguments are decay-copied into the task (like `std::thread`). Pass `std::ref(x)` to share.
- The return type is mapped with the result rule in section 4.2. A callable returning a reference is rejected at compile time.
- If the OS cannot start the thread, the returned task is already `failed` with `errc::resource_exhausted`. `run` itself never fails.

`task_state` meaning:

| State | Meaning |
| :--- | :--- |
| `pending` | queued or scheduled, not started (replaces `v0.1.0` `scheduled` and `queued`) |
| `running` | body executing |
| `completed` | body returned (replaces `v0.1.0` `done`). A domain error in the returned value is still `completed`. |
| `cancelled` | stopped before finishing, or body returned `errc::cancelled` |
| `failed` | could not run (closed pool, `resource_exhausted`, invalid `run_every` interval) or body returned an `mthread::error` other than `cancelled` |

`get` / `get_in` behavior:

- `get` takes the value out **once**. A second call returns `errc::misuse`. A `timed_out` or `cancelled` caused by the *wait* does not consume anything, so you can call again.
- `timed_out` and a stopped `stop_token` end only the wait. The task keeps running. Use `cancel()` to stop it.
- `cancelled` can mean "your token fired" or "the task was cancelled"; check `state()` to tell them apart.
- `get` from inside the task itself returns `errc::misuse` instead of deadlocking.
- Dropping a `task` cancels and joins it. That is why it is `[[nodiscard]]`; use `pool.post` when you really want fire-and-forget.

Removed from v0.1.0: the copyable, repeatable-wait task. One owner cancels on drop, which removes the "which copy cancels?" question.

#### Worker pool (`:worker_pool`)

```cpp
enum class priority : std::uint8_t { low, normal, high };     // aging after 100ms / 250ms, as in v0.1.0

class worker_pool {
public:
    worker_pool();                                      // hardware_concurrency(), at least 1
    explicit worker_pool(std::size_t threads);          // 0 is clamped to 1
    static result<worker_pool> create(std::size_t threads);   // 0 -> invalid_argument

    template <class Fn, class... Args> auto run(Fn&& fn, Args&&... args) -> task</* R */>;
    template <class Fn, class... Args> auto run(priority p, Fn&& fn, Args&&... args) -> task</* R */>;
    template <class Fn, class... Args> auto run_after(duration d, Fn&& fn, Args&&... args) -> task</* R */>;
    template <class Fn, class... Args> auto run_at(time_point t, Fn&& fn, Args&&... args) -> task</* R */>;
    template <class Fn, class... Args> auto run_every(duration interval, Fn&& fn, Args&&... args) -> task<void>;

    template <class Fn, class... Args> result<void> post(Fn&& fn, Args&&... args);  // NEW

    template <class Fn> result<void> scope(Fn&& fn);    // structured scope on this pool

    result<void> close() noexcept;                      // graceful
    void stop() noexcept;                               // immediate
    std::size_t threads() const noexcept;               // NEW
    pool_state state() const noexcept;                  // as in v0.1.0

    ~worker_pool();                                     // close(), then join
};
```

Behavior:

- `run` returns `task<R>` directly. On a closed pool the task is already `failed` with `errc::closed`, so the error shows up where you read the result, once, and not at submission.
- `post(fn)` is for work whose outcome nobody reads. It requires `fn` to return `void` (checked with `static_assert`), so no value or error can vanish silently. It returns `closed` or `resource_exhausted` at submission. `fn` may still take a `stop_token`.
- `run_at` takes `mthread::time_point` only (mixed-clock compile-fail case stays).
- `run_every` repeats until cancelled. `fn` may return `void` or `result<void>`; returning an error stops the repetition and fails the task with that error. Missed ticks are skipped, not replayed. Negative intervals return a pre-failed `task<void>` with `errc::invalid_argument` (`0ms` remains valid).
- `stop()` is allowed from a pool worker thread (it requests stop and cancels work without joining, leaving joining to the external owner or destructor). Calling `close()` from one of the pool's own workers returns `errc::misuse`.
- `worker_pool` is move-only, mutating methods are non-`const`, and using a moved-from pool asserts via `MTHREAD_REQUIRE`.
- Construction never fails. If the OS cannot start any worker, the pool starts closed and every submission fails with `resource_exhausted`. If only some start, the pool runs with fewer. `create()` reports either case as an error instead.

#### Scopes (`:scope`)

```cpp
template <class R>
class scoped_task {                          // non-cancelling shared handle; not [[nodiscard]]
public:
    task_state state() const noexcept;
    bool done() const noexcept;
    void cancel() noexcept;
    result<R> get(stop_token st = {});
    result<R> get_in(deadline d, stop_token st = {});
};

class task_scope {
public:
    template <class Fn, class... Args>
    auto run(Fn&& fn, Args&&... args) -> scoped_task</* R */>;

    stop_token token() const noexcept;       // NEW: fires on cancel_all()
    void cancel_all() noexcept;
};

// Dedicated thread per s.run(); safe when tasks block on each other.
template <class Fn> result<void> scope(Fn&& fn);          // fn: void(task_scope&)
// Same shape, tasks share the pool's workers (worker_pool::scope).
```

Behavior:

- The scope body runs on the calling thread. When it returns, the scope **joins every task** before `scope(...)` returns.
- `scoped_task` holds a `std::shared_ptr` to task state and does not cancel on drop: ignoring it is fine, destroying it does nothing, and reading `state()`, `done()`, or calling `get()` on a saved `scoped_task` after `scope(...)` returns is safe.
- Results follow the same rule as `run`: values and domain errors live in each task's own `get()`.
- The `result<void>` returned by `scope` is the **first execution error** of any task: a launch failure (`closed`, `resource_exhausted`) or a body that returned an `mthread::error` other than `cancelled`. Domain errors never count, and tasks stopped by `cancel_all()` are not failures.
- Siblings are **not** cancelled automatically when one fails. Call `s.cancel_all()` if the pipeline should stop together.
- `pool.scope` runs tasks on pool workers. If there are more blocking tasks than workers and they wait on each other, the scope can stall. Use `mthread::scope` for producer/consumer shapes.
- Calling `pool.scope` from that pool's own worker returns `errc::misuse` without running `fn`, because the join would occupy the worker.

---

### 3.4 `mthread.diag` after the split

- Keeps `std::formatter` for `version_info`, `time_point`, `stop_token`, `task_state`, `pool_state`, `priority`.
- No longer owns `errc` or `error` (now in core).
- `MTHREAD_ENABLE_DIAG=OFF` builds can print errors and run every example.

---

## 4. Behavior reference

### 4.1 Waiting rules (all blocking calls)

1. **Completion wins.** If the call can finish without blocking, it finishes, even when the `deadline` has expired or the token is already stopped. This is what makes `get_in(0ms)` and `try_hold()` work as polls.
2. **Otherwise the wait ends on the first of:** the operation completing, the `deadline` expiring (`timed_out`), the token stopping (`cancelled`), or the object closing (`closed`).
3. **Cancellation beats timeout** if both are true when the thread wakes.
4. A `deadline` is absolute. Sharing one across a sequence of calls shortens each later wait, and the sequence as a whole honors the budget.
5. A timed-out or cancelled wait has no side effects: nothing is acquired, queued, consumed or moved from.

### 4.2 Errors: execution vs. domain

| Layer | Type | Describes |
| :--- | :--- | :--- |
| Execution | `mthread::error` | timeouts, cancellation, closed objects, misuse, resource exhaustion |
| Domain | whatever you return | parse failures, validation, business rules |

**Result rule** (one rule, used by `run`, `pool.run*`, `scope`, `guarded::with_in`):

| Callable returns | Task / call type | Notes |
| :--- | :--- | :--- |
| `T` or `void` | `task<T>` / `task<void>` | the common case |
| `mthread::result<U>` | `task<U>` | the error becomes the task's execution error (`failed`, or `cancelled` for `errc::cancelled`) |
| `std::expected<T, E>` | `task<std::expected<T, E>>` | **not** unwrapped; `E` is domain data |
| `T&` / `const T&` | compile error | return by value |

Consequence: you never need `mthread::result` in business logic, but you can use it where an execution error is the honest answer.

Reading a task with a domain error is deliberately two checks, one per layer:

```cpp
auto outcome = t.get_in(budget);             // result<std::expected<int, parse_err>>
if (!outcome) { /* execution failed: timed_out, cancelled, closed, ... */ }
else if (!*outcome) { /* the task ran; the domain said no */ }
else { /* *outcome is std::expected<int, parse_err>, *(*outcome) is the int */ }
```

Errors by operation:

| Operation | Possible `errc` |
| :--- | :--- |
| `lock::hold(tok)`, `guarded::with(tok, ...)` | `cancelled`, `misuse` |
| `lock::hold_in`, `guarded::with_in` | `timed_out`, `cancelled`, `misuse` |
| `limit::hold(tok)`, `limit::hold_in` | `cancelled`, `timed_out` |
| `queue::put*` | `closed`, `timed_out`, `cancelled` |
| `queue::get*` | `closed` (closed and drained), `timed_out`, `cancelled` |
| `event::await*` | `timed_out`, `cancelled` |
| `task::get*`, `scoped_task::get*` | `timed_out`, `cancelled`, `misuse` (second get, self-wait), plus the task's own failure (`closed`, `resource_exhausted`, an error it returned) |
| `pool.post` | `closed`, `resource_exhausted` |
| `pool.close()` | `misuse` (from a pool worker) |
| `pool.scope`, `scope` | first execution error, or `misuse` (nested on own worker) |
| `X::create(...)` | `invalid_argument`, `resource_exhausted` |

### 4.3 Cancellation

- Cancellation is cooperative everywhere. A running body only stops when it checks its token (`requested()`, `check()`, `sleep()`) or blocks on a call that was given the token.
- `task::cancel()`, `~task()`, `scoped_task::cancel()`, `task_scope::cancel_all()`, `pool.stop()` and `stop_source::request_stop()` all work by requesting stop. None of them interrupts a thread.
- Calls made **without** a token cannot be interrupted. Long-running tasks should pass their injected token to every blocking call.

### 4.4 Lifetime and shutdown

| Event | What happens |
| :--- | :--- |
| `~task()` | request stop, join. The body sees `stop_token::requested()`. |
| `~worker_pool()` | `close()`, then join. |
| `pool.close()` | refuse new work (`closed`). Tasks already queued or running finish. Pending `run_after` / `run_at` tasks and `run_every` tasks that are not yet running are **cancelled**, so shutdown never waits for a timer. |
| `pool.stop()` | refuse new work, cancel everything queued, request stop on running tasks, join. Allowed from a pool worker, where it requests stop without joining. |
| `queue::close()` | no more `put`; `get` drains, then reports `closed`. |
| end of `scope(...)` | all tasks joined, then the first execution error (if any) is returned. |

### 4.5 Misuse policy

Programming mistakes are classified by whether the call can report them:

- **Fallible call (returns `result`)**: reports `errc::misuse`. Examples: re-entrant `lock::hold(tok)`, `task::get` on itself, second `get`, `close()` or nested `pool.scope` on an own worker.
- **Infallible call (returns a value)**: contract violation, reported through the always-on `MTHREAD_REQUIRE` assert hook and terminates in all build modes (`NDEBUG` included). Examples: `lock::hold()` re-entry, `guarded::with()` re-entry, `limit(0)`, `queue<T>(0)`, and calling methods on moved-from handles.
- **Untrusted input**: use `create(...)`, which turns bad input into `errc::invalid_argument`.

### 4.6 Exception-free parity

- No new public API throws, and every new API is added to `tests/unit/test_no_except_parity.cpp`.
- When exceptions are enabled, an exception escaping a task body is captured with `error_from_current_exception()` and the task fails, as in v0.1.0.
- Nothing public uses `virtual` or RTTI. `stop_token::on_request`, task storage and pimpl states stay `-fno-rtti`-safe.

---

## 5. Complete example

```cpp
import std;
import mthread;

using namespace std::chrono_literals;

enum class parse_err { empty, invalid };

int main() {
    mthread::stopwatch timer;
    mthread::deadline budget = 1s;           // one budget shared by every wait below
    mthread::guarded<int> total{0};
    mthread::queue<int> jobs(16);

    // Producer and consumers block on each other, so they get dedicated threads.
    auto piped = mthread::scope([&](mthread::task_scope& s) {
        s.run([&]() -> mthread::result<void> {                  // producer
            for (int i = 1; i <= 10; ++i) {
                if (auto sent = jobs.put_in(i, budget); !sent) {
                    jobs.close();
                    return std::unexpected(sent.error());
                }
            }
            jobs.close();
            return {};
        });

        for (int w = 0; w < 2; ++w) {
            s.run([&]() -> mthread::result<void> {              // consumer
                while (true) {
                    auto item = jobs.get_in(budget);
                    if (!item) {
                        if (item.error() == mthread::errc::closed) return {};  // drained
                        return std::unexpected(item.error());   // timed out or cancelled
                    }
                    total.with([&](int& sum) { sum += *item; });
                }
            });
        }
    });

    if (!piped) {
        std::println(std::cerr, "pipeline failed: {}", piped.error());
        return 1;
    }

    // A task with a domain error of its own.
    auto parse = mthread::run(
        [](mthread::stop_token, std::string_view text) -> std::expected<int, parse_err> {
            if (text.empty()) return std::unexpected(parse_err::empty);
            int value = 0;
            auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (ec != std::errc{} || end != text.data() + text.size()) {
                return std::unexpected(parse_err::invalid);
            }
            return value;
        },
        "42");

    auto outcome = parse.get_in(budget);
    if (!outcome) {
        std::println(std::cerr, "execution failed: {}", outcome.error());
        return 1;
    }
    if (!*outcome) {
        std::println(std::cerr, "parse failed: {}", std::to_underlying(outcome->error()));
        return 1;
    }

    std::println("Parsed: {}, Sum: {}, Elapsed: {}",
                 **outcome, total.load(), timer.elapsed<std::chrono::milliseconds>());
}
```

Pool-based fan-out, where tasks do not wait on each other:

```cpp
mthread::worker_pool pool;                       // one worker per hardware thread

auto doubled = pool.run(mthread::priority::high, [](int x) { return x * 2; }, 21);
auto status  = pool.post([] { /* fire and forget */ });   // result<void>
auto tick    = pool.run_every(250ms, [](mthread::stop_token) { /* poll */ });

if (auto v = doubled.get_in(500ms)) std::println("{}", *v);
tick.cancel();
```

---

## 6. Migration from `v0.1.0`

| `v0.1.0` | After this update |
| :--- | :--- |
| `make_lock()` | `lock{}` |
| `lock.hold(opts)` | `hold()`, `hold(token)`, `hold_in(deadline, token)`, `try_hold()` |
| `make_limit(n)` | `limit(n)` or `limit::create(n)` |
| `make_queue<T>(n)` | `queue<T>(n)` or `queue<T>::create(n)` |
| `queue.put(v)` / `.get()` with options | `put`, `put_in`, `get`, `get_in` |
| `make_event()`, `event.wait(opts)` → `bool` | `event{}`, `await`, `await_in` → `result<void>` |
| `wait_options{.timeout = 500ms, .stop = tok}` | `_in(500ms, tok)` or a trailing `tok` |
| `task.wait(opts)` | `get`, `get_in` |
| copyable `task`, repeatable `wait()` | move-only `task`, single `get()` |
| `workers(n)` → `result<worker_pool>` | `worker_pool(n)` or `worker_pool::create(n)` |
| `pool.run(...)` → `result<task<T>>` | `pool.run(...)` → `task<T>` |
| `[](...) -> result<T> { return ok(v); }` | still works; `-> T { return v; }` now works too |
| `stop.sleep(10ms)` | unchanged (takes a `deadline`) |
| `stop.on_request(unique_fn)` | `stop.on_request(callable)` |
| `std::formatter<error>` in `mthread.diag` | in `mthread.core` |
| (none) | `deadline`, `stopwatch`, `guarded<T>`, `post`, `scope`, `scoped_task`, `try_hold`, `errc::resource_exhausted` |

Compatibility policy: this is a breaking change, allowed pre-1.0. No deprecated aliases are kept, because the old and new shapes disagree on return types and could not share a name. Record it in `CHANGELOG.md` under "Changed" and "Removed".

---

## 7. Added, changed, removed

**Added**

- `deadline` (implicit from durations, shareable) and count-up `stopwatch`.
- `guarded<T>` with `with`, `with(token, ...)`, `with_in`, `load`, `store`.
- `try_hold()` on `lock` and `limit`.
- `queue::closed()`, `size()`, `capacity()`; non-consuming `put(T&&)`.
- `pool.post`, `pool.threads()`, `task::done()`.
- `task_scope::token()`, `scoped_task<R>`, `mthread::scope`, `pool.scope` returning `result<void>`.
- `errc::resource_exhausted`; `operator==(error, errc)`; `errc` / `error` formatters in core.
- `T::create(...)` as the single spelling of validated construction.

**Changed**

- Blocking calls use `_in(deadline, token)` instead of an options bag.
- `event::wait(bool)` → `await(result<void>)`.
- `run` accepts plain return types; `mthread::result<U>` still unwraps.
- `pool.run` returns `task<R>`; a closed pool shows up in `get()`.
- `stop_token::sleep` takes a `deadline`; `on_request` is a template.
- `task::get` moves the value out once.

**Removed**

- `wait_options`, `core::detail::wait_with_options()`.
- `make_lock`, `make_limit`, `make_queue`, `make_event`, `workers`.
- Countdown `stopwatch`, `stopwatch::remaining()`, free `sleep_for`, `stop_token::sleep(stopwatch)`.
- Copyable, repeatable-wait `task`.
- `unique_fn` from public signatures.

---

## 8. Implementation plan

Each phase must build and pass `dev`, `release`, `asan` and `no-except` before the next one starts.

### Phase 1: `mthread.core`

1. `time.cppm`: add `deadline` and the count-up `stopwatch`; remove countdown mode.
2. `result.cppm`: add `errc::resource_exhausted`, `operator==(error, errc)`, `errc` / `error` formatters. Keep `error` at 1 byte.
3. `stop.cppm` / `stop.cpp`: `sleep(deadline)`, templated `on_request`, internal wait helper over `(deadline, stop_token)`, delete `wait_options`.
4. `diag/formatters.cppm`: drop `errc` / `error` specializations.

### Phase 2: `mthread.sync`

1. Constructors and `create()` for `lock`, `limit`, `queue<T>`, `event`; remove `make_*`.
2. Overload families: `hold()`, `hold(tok)`, `hold_in(...)`, `try_hold()`; `put` / `put_in`, `get` / `get_in`; `await` / `await_in`.
3. New partition `mthread.sync:guarded`; re-export it from `sync.cppm`.
4. `queue::put(T&&)` moves only on success; add `closed()`, `size()`, `capacity()`.
5. `lock` always-on re-entry check; fallible overloads return `misuse`.

### Phase 3: `mthread.exec`

1. `task.cppm`: move-only `task<T>`, `get` / `get_in`, `done()`, result rule, `resource_exhausted` on thread-start failure.
2. `worker_pool.cppm` / `exec.cpp`: direct `run*` returns, `post`, `create`, `threads()`, close/stop semantics from section 4.4, never-failing constructor.
3. New partition `mthread.exec:scope` with `task_scope`, `scoped_task`, `mthread::scope`, `worker_pool::scope`; re-export from `exec.cppm`.
4. Update `CMakeLists.txt` `FILE_SET` entries for the two new partitions.

### Phase 4: tests, examples, docs

- **Layout** (`test_layout.cpp`): `sizeof(error) == 1`, `sizeof(deadline) == sizeof(time_point)`, `stopwatch` size.
- **Unit tests** per behavior in section 4: completion-wins on expired deadline, cancel-beats-timeout, shared deadline across calls, `put` leaves the value intact on failure, close-drain on queue, `try_hold` under contention, `with` rejects references, single `get`, self-`get` misuse, `post` rejects non-void, closed-pool task fails with `closed`, `close()` cancels pending timers, scope returns the first execution error but not domain errors, nested `pool.scope` misuse.
- **No-except parity**: every new public call.
- **Compile-fail** (extend the 14 cases): unitless `get_in(10)`, ignored `task`, reference-returning `with` / `run`, `post` with a value-returning callable, `std::expected` flattened by mistake is *not* an error (positive test), `on_request` with a throwing callable.
- **Examples**: rewrite `01`–`04` with the new calls; `04` uses `mthread::scope`.
- **Docs**: update `README.md` quick example and module list, `CHANGELOG.md`, `plan/`, `AGENTS.md` (file inventory for the two new partitions, naming rules, removed names), then run the repository checklist: `clang-format`, `clang-tidy`, `ctest` on `dev`, `release`, `asan`, `no-except`, `release-shared`, and `python3 scripts/check_cache_lines.py`.

---

## 9. Decisions to confirm

1. **Implicit `duration` → `deadline`.** Keeps `get_in(500ms)` readable with one overload. Cost: `deadline` is a conversion target, so a stray duration silently becomes "from now".
2. **Move-only `task`.** Simpler ownership; loses repeated `wait()` for copyable results.
3. **`create` instead of `try_create`.** Frees the `try_` prefix for "never blocks". Say so if you prefer `try_create` for symmetry with the original spec.
4. **`hold()` terminates on re-entry in release builds.** The alternative is to document a deadlock.
5. **`close()` cancels not-yet-running timers.** Required so destruction cannot hang on `run_every` or far-future `run_after`.
6. **No automatic sibling cancellation in scopes.** Predictable, at the price of one explicit `cancel_all()`.
7. **Version number.** Tagged as **`v0.1.1-beta`** (`VERSION` = `0.1.1` per strict SemVer CMake rules), preserving `v0.1.5` and `v0.2.0` on the roadmap.
