#include <mthread/macros.hpp>

import std;
import mthread;

using namespace std::chrono_literals;

#if defined(MTHREAD_CF_IGNORED_RESULT)
[[nodiscard]] mthread::result<int> cf_compute() {
    return 1;
}
void cf_run() {
    cf_compute();
}

#elif defined(MTHREAD_CF_IGNORED_ERROR)
mthread::error cf_check() {
    return mthread::errc::misuse;
}
void cf_run() {
    cf_check();
}

#elif defined(MTHREAD_CF_BARE_INT_ERROR)
void cf_run() {
    [[maybe_unused]] mthread::error err{42};
}

#elif defined(MTHREAD_CF_IGNORED_TASK)
void cf_run() {
    mthread::spawn([] {});
}

#elif defined(MTHREAD_CF_IGNORED_POOL_STOP)
void cf_run() {
    mthread::worker_pool pool{1};
    pool.stop();
}

#elif defined(MTHREAD_CF_COPY_STOP_HOOK)
void cf_run() {
    mthread::stop_source src;
    auto h1 = src.token().on_request([]() noexcept {});
    [[maybe_unused]] auto h2 = h1;
}

#elif defined(MTHREAD_CF_COPY_LOCK_GUARD)
void cf_run() {
    mthread::lock lk;
    auto g1 = lk.hold();
    [[maybe_unused]] auto g2 = g1;
}

#elif defined(MTHREAD_CF_COPY_LIMIT_GUARD)
void cf_run() {
    mthread::limit lim{1};
    auto g1 = lim.hold();
    [[maybe_unused]] auto g2 = g1;
}

#elif defined(MTHREAD_CF_THROWING_STOP_CALLBACK)
void cf_throwing() noexcept(false) {}
void cf_run() {
    mthread::stop_source src;
    [[maybe_unused]] auto h = src.token().on_request(cf_throwing);
}

#elif defined(MTHREAD_CF_THROWING_WEAK_STOP_CALLBACK)
void cf_throwing_weak(int&) noexcept(false) {}
void cf_run() {
    mthread::stop_source src;
    auto owner = std::make_shared<int>(1);
    [[maybe_unused]] auto h =
        src.token().on_request_weak(std::weak_ptr<int>{owner}, cf_throwing_weak);
}

#elif defined(MTHREAD_CF_UNITLESS_SLEEP)
void cf_run() {
    mthread::stop_token tok;
    [[maybe_unused]] bool ok = tok.sleep(250);
}

#elif defined(MTHREAD_CF_UNITLESS_GET_IN)
void cf_run() {
    mthread::queue<int> q{2};
    [[maybe_unused]] auto r = q.get_in(10);
}

#elif defined(MTHREAD_CF_UNITLESS_PUT_IN)
void cf_run() {
    mthread::queue<int> q{2};
    [[maybe_unused]] auto r = q.put_in(10, 1);
}

#elif defined(MTHREAD_CF_OLD_PUT_IN_ORDER)
void cf_run() {
    mthread::queue<int> q{2};
    [[maybe_unused]] auto r = q.put_in(1, 10ms);
}

#elif defined(MTHREAD_CF_UNITLESS_RUN_AFTER)
void cf_run() {
    mthread::worker_pool pool{1};
    [[maybe_unused]] auto t = pool.run_after(250, [] {});
}

#elif defined(MTHREAD_CF_UNITLESS_RUN_EVERY)
void cf_run() {
    mthread::worker_pool pool{1};
    [[maybe_unused]] auto t = pool.run_every(250, [] {});
}

#elif defined(MTHREAD_CF_MIXED_CLOCK_RUN_AT)
void cf_run() {
    mthread::worker_pool pool{1};
    [[maybe_unused]] auto t = pool.run_at(std::chrono::system_clock::now(), [] {});
}

#elif defined(MTHREAD_CF_REF_RETURN_GUARDED_WITH)
void cf_run() {
    mthread::guarded<int> g{1};
    [[maybe_unused]] auto& r = g.with([](int& x) -> int& { return x; });
}

#elif defined(MTHREAD_CF_REF_RETURN_SPAWN)
void cf_run() {
    auto t = mthread::spawn([]() -> int& {
        static int x = 0;
        return x;
    });
    (void)t;
}

#elif defined(MTHREAD_CF_POST_NON_VOID)
void cf_run() {
    mthread::worker_pool pool{1};
    [[maybe_unused]] auto r = pool.post([] { return 42; });
}

#elif defined(MTHREAD_CF_COPY_LOCK)
void cf_run() {
    mthread::lock a;
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_LIMIT)
void cf_run() {
    mthread::limit a{1};
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_QUEUE)
void cf_run() {
    mthread::queue<int> a{1};
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_EVENT)
void cf_run() {
    mthread::event a;
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_GUARDED)
void cf_run() {
    mthread::guarded<int> a{1};
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_WORKER_POOL)
void cf_run() {
    mthread::worker_pool a{1};
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_TASK)
void cf_run() {
    auto a = mthread::spawn([] {});
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_RW_LOCK)
void cf_run() {
    mthread::rw_lock a;
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_READ_GUARD)
void cf_run() {
    mthread::rw_lock rw;
    auto g1 = rw.hold_shared();
    [[maybe_unused]] auto g2 = g1;
}

#elif defined(MTHREAD_CF_COPY_WRITE_GUARD)
void cf_run() {
    mthread::rw_lock rw;
    auto g1 = rw.hold();
    [[maybe_unused]] auto g2 = g1;
}

#elif defined(MTHREAD_CF_COPY_LATCH)
void cf_run() {
    mthread::latch a{1};
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_BARRIER)
void cf_run() {
    mthread::barrier a{1};
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_SHARDED_COUNTER)
void cf_run() {
    mthread::sharded_counter a;
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_SLAB_ALLOCATOR)
void cf_run() {
    mthread::slab_allocator a{8};
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_EBR_DOMAIN)
void cf_run() {
    mthread::ebr_domain a;
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_EBR_GUARD)
void cf_run() {
    mthread::ebr_domain a;
    auto g1 = a.pin();
    [[maybe_unused]] auto g2 = g1;
}

#elif defined(MTHREAD_CF_COPY_HAZARD_DOMAIN)
void cf_run() {
    mthread::hazard_domain a;
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_HAZARD_GUARD)
void cf_run() {
    mthread::hazard_domain a;
    std::atomic<int*> slot{nullptr};
    auto g1 = a.protect(slot);
    [[maybe_unused]] auto g2 = g1;
}

#elif defined(MTHREAD_CF_COPY_SPSC_SENDER)
void cf_run() {
    auto [tx, rx] = mthread::spsc_queue<int>::create(1).value();
    [[maybe_unused]] auto tx2 = tx;
    (void)rx;
}

#elif defined(MTHREAD_CF_COPY_SPSC_RECEIVER)
void cf_run() {
    auto [tx, rx] = mthread::spsc_queue<int>::create(1).value();
    [[maybe_unused]] auto rx2 = rx;
    (void)tx;
}

#elif defined(MTHREAD_CF_COPY_ONESHOT_SENDER)
void cf_run() {
    auto [tx, rx] = mthread::oneshot<int>::create().value();
    [[maybe_unused]] auto tx2 = tx;
    (void)rx;
}

#elif defined(MTHREAD_CF_COPY_ONESHOT_RECEIVER)
void cf_run() {
    auto [tx, rx] = mthread::oneshot<int>::create().value();
    [[maybe_unused]] auto rx2 = rx;
    (void)tx;
}

#elif defined(MTHREAD_CF_COPY_WATCH_SENDER)
void cf_run() {
    auto [tx, rx] = mthread::watch<int>::create(0).value();
    [[maybe_unused]] auto tx2 = tx;
    (void)rx;
}

#elif defined(MTHREAD_CF_COPY_WATCH_RECEIVER)
void cf_run() {
    auto [tx, rx] = mthread::watch<int>::create(0).value();
    [[maybe_unused]] auto rx2 = rx;
    (void)tx;
}

#elif defined(MTHREAD_CF_IGNORED_SPSC_TRY_PUT)
void cf_run() {
    auto [tx, rx] = mthread::spsc_queue<int>::create(1).value();
    tx.try_put(1);
    (void)rx;
}

#elif defined(MTHREAD_CF_IGNORED_ONESHOT_TRY_GET)
void cf_run() {
    auto [tx, rx] = mthread::oneshot<int>::create().value();
    rx.try_get();
    (void)tx;
}

#elif defined(MTHREAD_CF_BAD_FORMAT)
void cf_run() {
    mthread::error err{mthread::errc::timed_out};
    [[maybe_unused]] auto s = std::format("{:invalid}", err);
}

#elif defined(MTHREAD_CF_BAD_FORMAT_DIAG)
void cf_run() {
    [[maybe_unused]] auto s = std::format("{:invalid}", mthread::task_state::running);
}

#elif defined(MTHREAD_CF_THROW_IN_NOEXCEPT)
void cf_run() {
    [[maybe_unused]] int x = mthread::value_or_throw(mthread::ok(1));
}

#elif defined(MTHREAD_CF_HIDDEN_FN)
void cf_run() {
    [[maybe_unused]] mthread::fn::unique_fn<void() noexcept> f{};
}

#elif defined(MTHREAD_CF_HIDDEN_TIME)
void cf_run() {
    [[maybe_unused]] auto d = mthread::time::saturating_duration(10ms);
}

#elif defined(MTHREAD_CF_HIDDEN_WAIT)
void cf_run() {
    mthread::stop_source src;
    std::mutex m;
    std::condition_variable cv;
    [[maybe_unused]] auto h = mthread::wait::make_wakeup_hook(src.token(), m, cv);
}

#elif defined(MTHREAD_CF_HIDDEN_OS)
void cf_run() {
    [[maybe_unused]] mthread::os::os_thread t{};
}

#elif defined(MTHREAD_CF_HIDDEN_SYNC_RELEASE)
void cf_run() {
    mthread::sync::release_lock_state({});
}

#elif defined(MTHREAD_CF_HIDDEN_EXEC_ENQUEUE)
void cf_run() {
    [[maybe_unused]] auto r =
        mthread::exec::enqueue_ready({}, mthread::priority::normal, {}, {}, {});
}

#elif defined(MTHREAD_CF_COPY_SIM_SCHEDULER)
void cf_run() {
    mthread::sim_scheduler a{1};
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_SIM_TASK)
void cf_run() {
    mthread::sim_scheduler sched{1};
    auto a = sched.run([] { return 1; });
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_REF_RETURN_SIM_RUN)
void cf_run() {
    mthread::sim_scheduler sched{1};
    int x = 1;
    [[maybe_unused]] auto t = sched.run([&]() -> int& { return x; });
}

#elif defined(MTHREAD_CF_COPY_SIM_MANAGER)
void cf_run() {
    mthread::sim_manager a{1};
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_IGNORED_SIM_MANAGER_SHUTDOWN_IN)
void cf_run() {
    mthread::sim_manager a{1};
    a.shutdown_in(10ms);
}

#elif defined(MTHREAD_CF_COPY_MANAGER)
void cf_run() {
    mthread::manager a{{.compute_threads = 1}};
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_IGNORED_MANAGER_CLOSE)
void cf_run() {
    mthread::manager a{{.compute_threads = 1}};
    a.close();
}

#elif defined(MTHREAD_CF_IGNORED_MANAGER_STOP)
void cf_run() {
    mthread::manager a{{.compute_threads = 1}};
    a.stop();
}

#elif defined(MTHREAD_CF_IGNORED_MANAGER_SHUTDOWN_IN)
void cf_run() {
    mthread::manager a{{.compute_threads = 1}};
    a.shutdown_in(10ms);
}

#elif defined(MTHREAD_CF_MANAGER_PRIVATE_FN)
void cf_run() {
    mthread::manager a{{.compute_threads = 1}};
    (void)a;
    [[maybe_unused]] mthread::fn::unique_fn<void() noexcept> f{};
}

#elif defined(MTHREAD_CF_MANAGER_PRIVATE_OS)
void cf_run() {
    mthread::manager a{{.compute_threads = 1}};
    (void)a;
    [[maybe_unused]] mthread::os::os_thread t{};
}

#elif defined(MTHREAD_CF_COPY_CO_TASK)
void cf_run() {
    auto a = []() -> mthread::co_task<int> { co_return mthread::ok(1); }();
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_IGNORED_CO_TASK)
mthread::co_task<int> cf_coro() {
    co_return mthread::ok(1);
}
void cf_run() {
    cf_coro();
}

#elif defined(MTHREAD_CF_COPY_ASYNC_SCOPE)
void cf_run() {
    mthread::async_scope a;
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_STREAM)
void cf_run() {
    mthread::stream<int> a{1};
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_ASYNC_LOCK)
void cf_run() {
    mthread::async_lock a;
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_ASYNC_LOCK_GUARD)
void cf_run() {
    mthread::async_lock a;
    auto g1 = a.try_hold().value();
    [[maybe_unused]] auto g2 = g1;
}

#elif defined(MTHREAD_CF_COPY_ASYNC_LIMIT)
void cf_run() {
    mthread::async_limit a{1};
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_ASYNC_LIMIT_GUARD)
void cf_run() {
    mthread::async_limit a{1};
    auto g1 = a.try_hold().value();
    [[maybe_unused]] auto g2 = g1;
}

#elif defined(MTHREAD_CF_COPY_ASYNC_EVENT)
void cf_run() {
    mthread::async_event a;
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_COPY_STRAND)
void cf_run() {
    mthread::worker_pool pool{1};
    mthread::strand a{pool};
    [[maybe_unused]] auto b = a;
}

#elif defined(MTHREAD_CF_IGNORED_STREAM_TRY_PUT)
void cf_run() {
    mthread::stream<int> st{1};
    st.try_put(1);
}

#elif defined(MTHREAD_CF_IGNORED_STREAM_TRY_GET)
void cf_run() {
    mthread::stream<int> st{1};
    st.try_get();
}

#elif defined(MTHREAD_CF_REF_RETURN_THEN)
void cf_run() {
    auto a = []() -> mthread::co_task<int> { co_return mthread::ok(1); }();
    auto b = mthread::then(std::move(a), [](int&& x) -> int& { return x; });
    (void)b;
}

#elif defined(MTHREAD_CF_MANAGER_PRIVATE_EXEC_INTERNAL)
void cf_run() {
    mthread::manager a{{.compute_threads = 1}};
    (void)a;
    [[maybe_unused]] auto r =
        mthread::exec::enqueue_ready({}, mthread::priority::normal, {}, {}, {});
}
#endif

int main() {
    return 0;
}
