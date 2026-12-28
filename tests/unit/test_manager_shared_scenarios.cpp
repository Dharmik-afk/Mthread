#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mtest;

#if MTHREAD_ENABLE_MANAGER

using namespace std::chrono_literals;

namespace {

template <typename Manager> struct manager_traits;

template <> struct manager_traits<mthread::manager> {
    static mthread::manager make(std::uint64_t /*seed*/) {
        return mthread::manager::create({.compute_threads = 2}).value();
    }
    static void post_escape_hatch(mthread::manager& mgr, std::function<void()> fn) {
        MTHREAD_REQUIRE(mgr.compute().post(std::move(fn)).has_value());
    }
    static mthread::result<void> wait_idle(mthread::manager& mgr) {
        return mgr.wait_idle_in(500ms);
    }
    static mthread::result<void> shutdown_budget(mthread::manager& mgr,
                                                 std::chrono::milliseconds d) {
        return mgr.shutdown_in(mthread::deadline{d});
    }
    static auto run_in_cls(mthread::manager& mgr, std::chrono::milliseconds d,
                           const mthread::task_class& cls, const mthread::stop_token& tok,
                           std::function<int()> fn) {
        return mgr.run_in(mthread::deadline{d}, cls, tok, std::move(fn));
    }
};

#if MTHREAD_ENABLE_SIM
template <> struct manager_traits<mthread::sim_manager> {
    static mthread::sim_manager make(std::uint64_t seed) { return mthread::sim_manager{seed}; }
    static void post_escape_hatch(mthread::sim_manager& mgr, std::function<void()> fn) {
        MTHREAD_REQUIRE(mgr.scheduler().post(std::move(fn)).has_value());
    }
    static mthread::result<void> wait_idle(mthread::sim_manager& mgr) {
        return mgr.wait_idle_in(500ms);
    }
    static mthread::result<void> shutdown_budget(mthread::sim_manager& mgr,
                                                 std::chrono::milliseconds d) {
        return mgr.shutdown_in(d);
    }
    static auto run_in_cls(mthread::sim_manager& mgr, std::chrono::milliseconds d,
                           const mthread::sim_task_class& cls, const mthread::stop_token& tok,
                           std::function<int()> fn) {
        return mgr.run_in(d, cls, tok, std::move(fn));
    }
};
#endif

template <typename Manager> void run_escape_hatch_parity(std::uint64_t seed) {
    using traits = manager_traits<Manager>;
    auto mgr = traits::make(seed);
    std::atomic<bool> escape_ran{false};
    traits::post_escape_hatch(mgr, [&] { escape_ran.store(true, std::memory_order_release); });
    // Decision #16: wait_idle_in tracks only manager submissions, not escape-hatch work.
    EXPECT(traits::wait_idle(mgr).has_value());
    EXPECT_EQ(mgr.in_flight(), std::size_t{0});
    // close() still drains escape-hatch tasks on the underlying pool/scheduler.
    EXPECT(mgr.close().has_value());
    EXPECT(escape_ran.load(std::memory_order_acquire));
}

template <typename Manager> void run_run_every_parity(std::uint64_t seed) {
    using traits = manager_traits<Manager>;
    auto mgr = traits::make(seed);
    std::atomic<int> ticks{0};
    auto rep = mgr.run_every(5ms, [&] { ticks.fetch_add(1, std::memory_order_release); });
    EXPECT(traits::wait_idle(mgr).has_value());
    EXPECT(mgr.close().has_value());
    EXPECT(rep.done());
}

template <typename Manager> void run_admission_stop_precedence(std::uint64_t seed) {
    using traits = manager_traits<Manager>;
    auto mgr = traits::make(seed);
    auto cls = mgr.add_class(1).value();

    mthread::stop_source pre_cancelled;
    (void)pre_cancelled.request_stop();
    auto cancelled_res =
        traits::run_in_cls(mgr, 200ms, cls, pre_cancelled.token(), [] { return 1; });
    EXPECT_FALSE(cancelled_res.has_value());
    EXPECT((cancelled_res.error() == mthread::errc::cancelled));

    EXPECT(mgr.close().has_value());

    // Cancellation beats closed when caller token is already requested.
    auto cancel_over_close =
        traits::run_in_cls(mgr, 200ms, cls, pre_cancelled.token(), [] { return 2; });
    EXPECT_FALSE(cancel_over_close.has_value());
    EXPECT((cancel_over_close.error() == mthread::errc::cancelled));

    auto closed_res = traits::run_in_cls(mgr, 200ms, cls, {}, [] { return 3; });
    EXPECT_FALSE(closed_res.has_value());
    EXPECT((closed_res.error() == mthread::errc::closed));
}

#if MTHREAD_ENABLE_CORO
template <typename Manager> void run_coro_teardown_parity(std::uint64_t seed) {
    using traits = manager_traits<Manager>;
    auto mgr = traits::make(seed);

    auto make_suspending = [](mthread::async_event& started,
                              std::atomic<bool>& cancelled) -> mthread::co_task<void> {
        auto tok = co_await mthread::this_coro::stop_token();
        started.set();
        mthread::async_event gate;
        auto r = co_await gate.await(tok);
        if (!r && r.error() == mthread::errc::cancelled) {
            cancelled.store(true, std::memory_order_release);
        }
        co_return mthread::ok();
    };

    mthread::async_event sc_started;
    std::atomic<bool> sc_cancelled{false};
    auto sc = mgr.async_scope();
    EXPECT(sc.run(make_suspending(sc_started, sc_cancelled)).has_value());

    mthread::async_event direct_started;
    std::atomic<bool> direct_cancelled{false};
    auto direct = mgr.run(make_suspending(direct_started, direct_cancelled));
    // Direct run(co_task) counts in in_flight(); scope coroutines do not.
    EXPECT_EQ(mgr.in_flight(), std::size_t{1});

    EXPECT(mgr.stop().has_value());
    EXPECT(mgr.token().requested());
    EXPECT_EQ(sc.active(), std::size_t{0});
    EXPECT_EQ(mgr.in_flight(), std::size_t{0});
    EXPECT(direct.done());
    (void)direct.get();

    // async_scope() called after shutdown returns a pre-closed scope.
    auto closed_scope = mgr.async_scope();
    EXPECT(closed_scope.is_closed());
    auto rejected = closed_scope.run([]() -> mthread::co_task<void> { co_return mthread::ok(); }());
    EXPECT_FALSE(rejected.has_value());
    EXPECT((rejected.error() == mthread::errc::closed));
}
#endif

} // namespace

SUITE_BEGIN("mthread.manager.shared_scenarios", "[manager][sim][parity]")

TEST("shared escape-hatch, run_every, and admission precedence match on manager and sim_manager") {
    run_escape_hatch_parity<mthread::manager>(1);
    run_run_every_parity<mthread::manager>(2);
    run_admission_stop_precedence<mthread::manager>(3);
#if MTHREAD_ENABLE_SIM
    run_escape_hatch_parity<mthread::sim_manager>(1);
    run_run_every_parity<mthread::sim_manager>(2);
    run_admission_stop_precedence<mthread::sim_manager>(3);
#endif
}

TEST("shared close() wakes blocked admission with errc::closed") {
    auto mgr = mthread::manager::create({.compute_threads = 2}).value();
    auto cls = mgr.add_class(1).value();
    mthread::event started;
    mthread::event release;
    auto held = mgr.try_run(cls, [&] {
        started.set();
        (void)release.await();
        return 1;
    });
    REQUIRE(held.has_value());
    EXPECT(started.await().has_value());

    mthread::event ready;
    std::atomic<mthread::errc> err{mthread::errc::ok};
    std::thread waiter([&] {
        ready.set();
        auto r = mgr.run_in(500ms, cls, [] { return 2; });
        if (!r) {
            err.store(r.error().code(), std::memory_order_release);
        }
    });
    EXPECT(ready.await().has_value());
    std::this_thread::sleep_for(10ms);

    std::thread closer([&] { EXPECT(mgr.close().has_value()); });
    waiter.join();
    EXPECT_EQ(err.load(std::memory_order_acquire), mthread::errc::closed);
    release.set();
    closer.join();
    EXPECT_EQ(held->get().value(), 1);
}

#if MTHREAD_ENABLE_CORO
TEST("shared M4 scope and direct coroutine teardown match on manager and sim_manager") {
    run_coro_teardown_parity<mthread::manager>(10);
#if MTHREAD_ENABLE_SIM
    run_coro_teardown_parity<mthread::sim_manager>(10);
#endif
}
#endif

SUITE_END()

#else

SUITE_BEGIN("mthread.manager.shared_scenarios", "[manager]")

TEST("mthread.manager disabled") {
    EXPECT(true);
}

SUITE_END()

#endif
