#include <mthread/macros.hpp>

import std;
import mthread;
import mthread.os;

static_assert(MTHREAD_NO_EXCEPTIONS == 1);
static_assert(sizeof(mthread::error) == 1);
static_assert(alignof(mthread::error) == 1);
static_assert(std::is_trivially_copyable_v<mthread::error>);
static_assert(std::atomic<mthread::error>::is_always_lock_free);

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) ||                         \
    __has_feature(memory_sanitizer)
#define MTHREAD_PARITY_HAS_SANITIZER 1
#endif
#endif

#if !defined(MTHREAD_PARITY_HAS_SANITIZER) &&                                                      \
    (defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__))
#define MTHREAD_PARITY_HAS_SANITIZER 1
#endif

#if !defined(MTHREAD_PARITY_HAS_SANITIZER)
namespace {

thread_local bool g_track_allocs = false;
thread_local std::size_t g_alloc_count = 0;

void* tracked_malloc(std::size_t size) noexcept {
    if (g_track_allocs) {
        ++g_alloc_count;
    }
    return std::malloc(size == 0 ? 1 : size);
}

} // namespace

void* operator new(std::size_t size) {
    return tracked_malloc(size);
}
void* operator new[](std::size_t size) {
    return tracked_malloc(size);
}
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    return tracked_malloc(size);
}
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    return tracked_malloc(size);
}
void operator delete(void* ptr) noexcept {
    std::free(ptr);
}
void operator delete[](void* ptr) noexcept {
    std::free(ptr);
}
void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}
void operator delete[](void* ptr, std::size_t) noexcept {
    std::free(ptr);
}
#endif

using namespace std::chrono_literals;

namespace {

struct parity_coro {
    struct promise_type {
        mthread::result<int> value{mthread::fail(mthread::errc::misuse)};
        parity_coro get_return_object() noexcept {
            return {std::coroutine_handle<promise_type>::from_promise(*this)};
        }
        std::suspend_never initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        void return_value(mthread::result<int> res) noexcept { value = res; }
        void unhandled_exception() noexcept { std::abort(); }
    };
    std::coroutine_handle<promise_type> handle;
    ~parity_coro() {
        if (handle) {
            handle.destroy();
        }
    }
};

parity_coro run_co_try(bool should_fail) {
    auto step = [should_fail]() -> mthread::result<int> {
        if (should_fail) {
            return mthread::fail(mthread::errc::cancelled);
        }
        return mthread::ok(21);
    };
    MTHREAD_CO_TRY(v, step());
    co_return mthread::ok(v * 2);
}

struct non_default_val {
    explicit non_default_val(int x) noexcept : v(x) {}
    int v;
};

} // namespace

int main() {
    const auto ver = mthread::library_version();
    MTHREAD_ASSERT(ver.major == MTHREAD_VERSION_MAJOR);
    MTHREAD_ASSERT(ver.minor == MTHREAD_VERSION_MINOR);
    MTHREAD_ASSERT(ver.patch == MTHREAD_VERSION_PATCH);
    MTHREAD_ASSERT(ver.string == std::string_view{MTHREAD_VERSION_STRING});

    if (mthread::abi::umbrella_abi_version() <= 0 || mthread::abi::sync_abi_version() <= 0 ||
        mthread::abi::exec_abi_version() <= 0) {
        return 1;
    }

    // Error & result<T> without exceptions
    const auto ok_coro = run_co_try(false);
    MTHREAD_ASSERT(ok_coro.handle.promise().value.has_value());
    MTHREAD_ASSERT(*ok_coro.handle.promise().value == 42);

    const auto fail_coro = run_co_try(true);
    MTHREAD_ASSERT(!fail_coro.handle.promise().value.has_value());
    MTHREAD_ASSERT(fail_coro.handle.promise().value.error() == mthread::errc::cancelled);

    // Stop source / token / hook / link / on_request_weak
    mthread::stop_source src;
    bool hook_fired = false;
    auto hook = src.token().on_request([&hook_fired]() noexcept { hook_fired = true; });
    mthread::stop_source linked_child;
    linked_child.link(src.token());
    auto weak_owner = std::make_shared<int>(0);
    auto weak_hook = src.token().on_request_weak(std::weak_ptr<int>{weak_owner},
                                                 [](int& count) noexcept { ++count; });
    src.request_stop();
    MTHREAD_ASSERT(hook_fired);
    MTHREAD_ASSERT(linked_child.stop_requested());
    MTHREAD_ASSERT(*weak_owner == 1);
    MTHREAD_ASSERT(src.token().requested());
    hook.remove();
    weak_hook.remove();

    // Standalone spawn (including move-only & non-default-constructible)
    auto t = mthread::spawn(
        [](const mthread::stop_token& stop,
           std::unique_ptr<int> p) -> mthread::result<non_default_val> {
            if (!stop.sleep(mthread::deadline{2ms})) {
                return mthread::fail(mthread::errc::cancelled);
            }
            return mthread::ok(non_default_val{*p * 2});
        },
        std::make_unique<int>(21));
    auto t_res = t.get();
    MTHREAD_ASSERT(t_res.has_value());
    MTHREAD_ASSERT(t_res->v == 42);
    MTHREAD_ASSERT(t.done());

    // Spawn failure test seam under -fno-exceptions
    mthread::os::set_spawn_failure_countdown_for_test(0);
    auto failed_spawn = mthread::spawn([] { return 1; });
    MTHREAD_ASSERT(failed_spawn.state() == mthread::task_state::failed);
    MTHREAD_ASSERT(failed_spawn.get().error() == mthread::errc::resource_exhausted);
    mthread::os::set_spawn_failure_countdown_for_test(-1);

    // Worker pool, post, in_worker, stop, and scopes
    auto pool = mthread::worker_pool::create(2, {.affinity = mthread::affinity_policy::round_robin})
                    .value();
    MTHREAD_ASSERT(pool.threads() == 2);
    MTHREAD_ASSERT(!pool.in_worker());
    auto p_task = pool.run(mthread::priority::high, [&pool] {
        MTHREAD_ASSERT(pool.in_worker());
        return 10;
    });
    MTHREAD_ASSERT(p_task.get().value_or(0) == 10);
    MTHREAD_ASSERT(pool.post([] {}).has_value());

    mthread::guarded<int> scope_sum{0};
    auto ps = pool.scope(
        [&](mthread::task_scope& s) { s.run([&] { scope_sum.with([](int& v) { v += 5; }); }); });
    MTHREAD_ASSERT(ps.has_value());

    auto ts = mthread::thread_scope([&](mthread::task_scope& s) {
        auto h = s.run([&] { scope_sum.with([](int& v) { v += 7; }); });
        MTHREAD_ASSERT(h.get().has_value());
    });
    MTHREAD_ASSERT(ts.has_value());
    MTHREAD_ASSERT(scope_sum.load() == 12);
    MTHREAD_ASSERT(pool.stop().has_value());
    MTHREAD_ASSERT(pool.close().has_value());

    // Lock, guarded, limit, queue, event
    mthread::lock lk;
    {
        auto g = lk.hold();
        MTHREAD_ASSERT(g.active());
        MTHREAD_ASSERT(lk.hold(src.token()).error() == mthread::errc::misuse);
        MTHREAD_ASSERT(!lk.try_hold().has_value());
    }

    mthread::guarded<int> g_val{5};
    MTHREAD_ASSERT(g_val.with([](int& x) { return x * 2; }) == 10);
    g_val.store(7);
    MTHREAD_ASSERT(g_val.load() == 7);

    auto lim = mthread::limit::create(1).value();
    {
        auto s = lim.hold();
        MTHREAD_ASSERT(s.active());
        MTHREAD_ASSERT(lim.hold_in(1ms).error() == mthread::errc::timed_out);
    }

    auto q = mthread::queue<non_default_val>::create(2).value();
    MTHREAD_ASSERT(q.put(non_default_val{9}).has_value());
    MTHREAD_ASSERT(q.put_in(5ms, non_default_val{10}).has_value());
    MTHREAD_ASSERT(q.get().value().v == 9);
    MTHREAD_ASSERT(q.get_in(5ms).value().v == 10);

    // Split channels and errc::would_block under -fno-exceptions
    {
        auto [stx, srx] = mthread::spsc_queue<non_default_val>::create(1).value();
        MTHREAD_ASSERT(srx.try_get().error() == mthread::errc::would_block);
        MTHREAD_ASSERT(stx.try_put(non_default_val{11}).has_value());
        MTHREAD_ASSERT(stx.try_put(non_default_val{12}).error() == mthread::errc::would_block);
        MTHREAD_ASSERT(srx.try_get().value().v == 11);
        stx.close();
        MTHREAD_ASSERT(srx.try_get().error() == mthread::errc::closed);

        auto [otx, orx] = mthread::oneshot<non_default_val>::create().value();
        MTHREAD_ASSERT(orx.try_get().error() == mthread::errc::would_block);
        MTHREAD_ASSERT(otx.try_put(non_default_val{13}).has_value());
        MTHREAD_ASSERT(otx.try_put(non_default_val{14}).error() == mthread::errc::would_block);
        MTHREAD_ASSERT(orx.try_get().value().v == 13);

        auto [wtx, wrx] = mthread::watch<int>::create(1).value();
        wtx.store(2);
        auto wres = wrx.await_change(0);
        MTHREAD_ASSERT(wres.has_value() && wres->first == 2 && wres->second == 1);
    }

    mthread::rw_lock rw;
    {
        auto r = rw.hold_shared();
        MTHREAD_ASSERT(r.active());
        MTHREAD_ASSERT(!rw.try_hold().has_value());
        MTHREAD_ASSERT(!rw.try_hold_shared().has_value());
        MTHREAD_ASSERT(rw.hold_in(1ms).error() == mthread::errc::misuse);
        MTHREAD_ASSERT(rw.hold_shared_in(1ms).error() == mthread::errc::misuse);
    }
    {
        auto w = rw.hold();
        MTHREAD_ASSERT(w.active());
        MTHREAD_ASSERT(!rw.try_hold().has_value());
        MTHREAD_ASSERT(!rw.try_hold_shared().has_value());
        MTHREAD_ASSERT(rw.hold_in(1ms).error() == mthread::errc::misuse);
        MTHREAD_ASSERT(rw.hold_shared_in(1ms).error() == mthread::errc::misuse);
    }

    auto lat = mthread::latch::create(1).value();
    MTHREAD_ASSERT(!lat.is_ready());
    MTHREAD_ASSERT(lat.await_in(1ms).error() == mthread::errc::timed_out);
    MTHREAD_ASSERT(lat.arrive_and_await_in(0ms).has_value());
    MTHREAD_ASSERT(lat.is_ready());

    auto bar = mthread::barrier::create(2).value();
    bar.arrive_and_drop();
    MTHREAD_ASSERT(bar.arrive_and_await_in(1ms).has_value());

    mthread::sharded_counter sc;
    sc.add(3);
    sc.add(-1);
    MTHREAD_ASSERT(sc.load() == 2);
    MTHREAD_ASSERT(sc.take() == 2);
    MTHREAD_ASSERT(sc.load() == 0);

    mthread::event ev;
    MTHREAD_ASSERT(ev.await_in(1ms).error() == mthread::errc::timed_out);
    auto ev_hook = mthread::notify_on_stop(src.token(), ev);
    MTHREAD_ASSERT(!ev_hook.valid());
    MTHREAD_ASSERT(ev.is_set());
    ev.reset();
    ev.set();
    MTHREAD_ASSERT(ev.is_set());
    MTHREAD_ASSERT(ev.await().has_value());

    mthread::deadline dl{10ms};
    MTHREAD_ASSERT(dl.remaining<std::chrono::milliseconds>() <= 10ms);

#if MTHREAD_ENABLE_MANAGER
    {
        MTHREAD_ASSERT(mthread::abi::manager_abi_version() > 0);
        auto mgr =
            mthread::manager::create({
                                         .compute_threads = 2,
                                         .blocking_threads = 1,
                                         .topology = mthread::topology_policy::partition_cores,
                                     })
                .value();
        auto cls = mgr.add_class(1).value();
        auto mt = mgr.try_run(cls, [](int x) { return x + 1; }, 41);
        MTHREAD_ASSERT(mt.has_value() && mt->get().value() == 42);
        auto bg = mgr.run_blocking([] { return 7; });
        MTHREAD_ASSERT(bg.get().value() == 7);
        MTHREAD_ASSERT(mgr.post([] {}).has_value());
        MTHREAD_ASSERT(mgr.wait_idle_in(200ms).has_value());
        MTHREAD_ASSERT(mgr.shutdown_in(200ms).has_value());
    }
#endif

#if MTHREAD_ENABLE_MEMORY
    {
        MTHREAD_ASSERT(mthread::abi::memory_abi_version() > 0);
        auto slab = mthread::slab_allocator::create(8).value();
        void* p = slab.allocate(128);
        MTHREAD_ASSERT(p != nullptr);
        slab.deallocate(p);

        auto ebr = mthread::ebr_domain::create().value();
        int* ev_val = new int(7);
        {
            auto pin = ebr.pin();
            MTHREAD_ASSERT(pin.is_pinned());
            ebr.retire(ev_val);
        }
        ebr.try_reclaim();

        auto hp = mthread::hazard_domain::create().value();
        std::atomic<int*> slot{new int(9)};
        {
            auto guard = hp.protect(slot);
            MTHREAD_ASSERT(static_cast<bool>(guard) && *guard == 9);
            int* old = slot.exchange(nullptr, std::memory_order_acq_rel);
            hp.retire(old);
        }
        hp.reclaim();
    }
#endif

#if MTHREAD_ENABLE_DIAG
    const auto formatted = std::format("{}", mthread::error{mthread::errc::timed_out});
    MTHREAD_ASSERT(formatted == "timed out");
    const bool st_supported = mthread::stacktrace::is_supported();
    const auto trace = mthread::stacktrace::capture(0, 8);
    std::array<std::uintptr_t, 8> raw_pcs{};
    const std::size_t raw_count = mthread::stacktrace::capture_addresses(raw_pcs);
    MTHREAD_ASSERT(trace.empty() == (trace.size() == 0));
    if (st_supported) {
        MTHREAD_ASSERT(!trace.empty());
        MTHREAD_ASSERT(raw_count > 0);
        const auto trace_text = std::format("{}", trace);
        MTHREAD_ASSERT(!trace_text.empty());
        MTHREAD_ASSERT(!trace_text.ends_with('\n'));
    } else {
        MTHREAD_ASSERT(trace.empty());
        MTHREAD_ASSERT(raw_count == 0);
    }
    MTHREAD_ASSERT(mthread::stacktrace::capture(0, 0).empty());
#endif

#if MTHREAD_ENABLE_CORO
    {
        MTHREAD_ASSERT(mthread::abi::coro_abi_version() > 0);
        auto make_val = [](int x) -> mthread::co_task<int> {
            auto tok = co_await mthread::this_coro::stop_token();
            if (tok.requested()) {
                co_return mthread::fail(mthread::errc::cancelled);
            }
            co_return mthread::ok(x);
        };
        auto chained = mthread::then(make_val(20), [](int x) { return x + 22; });
        MTHREAD_ASSERT(mthread::sync_wait(std::move(chained)).value() == 42);

        mthread::async_lock alk;
        mthread::async_limit alim{1};
        mthread::async_event aev;
        auto ast = mthread::stream<non_default_val>::create(2).value();
        aev.set();
        auto sync_coro = [&]() -> mthread::co_task<int> {
            MTHREAD_CO_TRY(lg, co_await alk.hold());
            MTHREAD_CO_TRY(sg, co_await alim.hold());
            MTHREAD_CO_TRY_VOID(co_await aev.await());
            MTHREAD_CO_TRY_VOID(co_await ast.put(non_default_val{19}));
            MTHREAD_CO_TRY(item, co_await ast.get());
            (void)lg;
            (void)sg;
            co_return mthread::ok(item.v);
        };
        MTHREAD_ASSERT(mthread::sync_wait(sync_coro()).value() == 19);

        auto [pt, pc] = mthread::make_task_pair<int>();
        MTHREAD_ASSERT(pc.begin());
        pc.set_value(55);
        MTHREAD_ASSERT(pt.try_get().value() == 55);

#if MTHREAD_ENABLE_MANAGER
        auto cmgr = mthread::manager::create({.compute_threads = 2}).value();
        auto ct = cmgr.run(mthread::priority::high, make_val(12));
        MTHREAD_ASSERT(ct.get().value() == 12);
        auto cst = cmgr.strand();
        MTHREAD_ASSERT(cst.run([] { return 8; }).get().value() == 8);
        auto csc = cmgr.async_scope();
        MTHREAD_ASSERT(
            csc.run([]() -> mthread::co_task<void> { co_return mthread::ok(); }()).has_value());
        MTHREAD_ASSERT(cmgr.close().has_value());
#endif
    }
#endif

#if MTHREAD_ENABLE_SIM
    {
        auto sched_res = mthread::sim_scheduler::create(77);
        MTHREAD_ASSERT(sched_res.has_value());
        auto sched = std::move(*sched_res);
        auto sim_t = sched.run([] { return 42; });
        MTHREAD_ASSERT(sim_t.get().value() == 42);
        MTHREAD_ASSERT(sched.set_fault_policy({.reorder_window = 1}).has_value());
        MTHREAD_ASSERT(sched.close().has_value());
#if MTHREAD_ENABLE_MANAGER
        mthread::sim_manager smgr{88};
        auto cls_res = smgr.add_class(1);
        MTHREAD_ASSERT(cls_res.has_value());
        auto admitted = smgr.run(*cls_res, [] { return 9; });
        MTHREAD_ASSERT(admitted.has_value() && admitted->get().value() == 9);
        MTHREAD_ASSERT(smgr.shutdown_in(std::chrono::milliseconds{10}).has_value());
#endif
    }
#endif

#if !defined(MTHREAD_PARITY_HAS_SANITIZER)
    {
        g_alloc_count = 0;
        g_track_allocs = true;

        const auto z_ver = mthread::library_version();
        const mthread::error z_err{mthread::errc::misuse};
        const mthread::stop_token z_tok;
        const mthread::stop_hook z_hook;
        MTHREAD_ASSERT(z_ver.major == MTHREAD_VERSION_MAJOR);
        MTHREAD_ASSERT(z_err.is_error());
        MTHREAD_ASSERT(z_tok.check().has_value());
        MTHREAD_ASSERT(!z_hook.valid());
        MTHREAD_ASSERT(mthread::ok(123).value() == 123);
        MTHREAD_ASSERT(mthread::fail(mthread::errc::closed).error() == mthread::errc::closed);

        mthread::cache_aligned<std::atomic<int>> z_counter{0};
        z_counter->fetch_add(1, std::memory_order_relaxed);
        (*z_counter).fetch_add(1, std::memory_order_relaxed);
        z_counter.get().fetch_add(1, std::memory_order_relaxed);
        MTHREAD_ASSERT(z_counter.value.load(std::memory_order_relaxed) == 3);
        mthread::cpu_pause();
        mthread::cpu_yield();

        g_track_allocs = false;
        MTHREAD_ASSERT(g_alloc_count == 0);
    }
#endif

    return 0;
}
