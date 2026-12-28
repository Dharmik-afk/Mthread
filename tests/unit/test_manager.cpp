#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mthread.os;
import mtest;

#if MTHREAD_ENABLE_MANAGER

using namespace std::chrono_literals;

SUITE_BEGIN("mthread.manager", "[manager]")

TEST("manager M1 supports construction, adoption, escape hatches, and tracked submission") {
    EXPECT_GT(mthread::abi::manager_abi_version(), 0);

    // Spawn-failure test seam propagates resource_exhausted from manager::create.
    mthread::os::set_spawn_failure_countdown_for_test(0);
    auto failed_mgr = mthread::manager::create({.compute_threads = 2});
    mthread::os::set_spawn_failure_countdown_for_test(-1);
    EXPECT_FALSE(failed_mgr.has_value());
    EXPECT((failed_mgr.error() == mthread::errc::resource_exhausted));

    // Move-in pool adoption (Decision #18).
    auto adopted_pool = mthread::worker_pool::create(2).value();
    auto adopted_res = mthread::manager::create(std::move(adopted_pool));
    REQUIRE(adopted_res.has_value());
    auto mgr = std::move(*adopted_res);
    EXPECT_EQ(mgr.compute().threads(), std::size_t{2});
    EXPECT_EQ(mgr.in_flight(), std::size_t{0});
    EXPECT_FALSE(mgr.token().requested());

    auto t1 = mgr.run(mthread::priority::high, [](int a, int b) { return a + b; }, 20, 22);
    auto t2 = mgr.run_after(5ms, []() -> mthread::result<int> { return mthread::ok(99); });
    auto t3 = mgr.run_at(mthread::clock::now() + 5ms, [] { return 7; });
    EXPECT_EQ(t1.get().value(), 42);
    EXPECT_EQ(t2.get().value(), 99);
    EXPECT_EQ(t3.get().value(), 7);

    std::atomic<int> posted{0};
    EXPECT(mgr.post([&] { posted.fetch_add(1, std::memory_order_release); }).has_value());

    mthread::guarded<int> scope_sum{0};
    auto sc = mgr.scope(
        [&](mthread::task_scope& s) { s.run([&] { scope_sum.with([](int& v) { v += 11; }); }); });
    EXPECT(sc.has_value());
    EXPECT(mgr.wait_idle_in(500ms).has_value());
    EXPECT_EQ(mgr.in_flight(), std::size_t{0});
    EXPECT_EQ(posted.load(std::memory_order_acquire), 1);
    EXPECT_EQ(scope_sum.load(), 11);

    EXPECT(mgr.close().has_value());

    // Submissions after close fail cleanly with errc::closed.
    auto closed_task = mgr.run([] { return 1; });
    EXPECT_EQ(closed_task.state(), mthread::task_state::failed);
    EXPECT((closed_task.get().error() == mthread::errc::closed));
    EXPECT((mgr.post([] {}).error() == mthread::errc::closed));
}

TEST("manager M1 run_every never blocks wait_idle and stops on close") {
    auto mgr = mthread::manager::create({.compute_threads = 2}).value();
    std::atomic<int> ticks{0};
    auto reg = mgr.run_every(5ms, [&] { ticks.fetch_add(1, std::memory_order_release); });

    // Wait briefly so at least one tick fires, then confirm wait_idle succeeds immediately.
    const auto dl = mthread::deadline{200ms};
    while (ticks.load(std::memory_order_acquire) < 1 && !dl.expired()) {
        std::this_thread::sleep_for(1ms);
    }
    EXPECT_GE(ticks.load(std::memory_order_acquire), 1);
    EXPECT(mgr.wait_idle_in(200ms).has_value());
    EXPECT(mgr.close().has_value());
    EXPECT(reg.done());
}

TEST("manager M1 shutdown_in drains on time and forces stop on timeout") {
    // Drain completes before deadline -> returns ok().
    {
        auto mgr = mthread::manager::create({.compute_threads = 2}).value();
        std::atomic<bool> finished{false};
        auto t = mgr.run([&] {
            std::this_thread::sleep_for(15ms);
            finished.store(true, std::memory_order_release);
        });
        auto sd = mgr.shutdown_in(500ms);
        EXPECT(sd.has_value());
        EXPECT(finished.load(std::memory_order_acquire));
        EXPECT(t.get().has_value());
    }

    // Deadline expires while task runs -> requests root stop, cancels & joins, returns timed_out.
    {
        auto mgr = mthread::manager::create({.compute_threads = 1}).value();
        std::atomic<bool> saw_stop{false};
        auto t = mgr.run([&](const mthread::stop_token& tok) {
            (void)tok.sleep(mthread::deadline{500ms});
            saw_stop.store(tok.requested(), std::memory_order_release);
        });
        auto sd = mgr.shutdown_in(15ms);
        EXPECT_FALSE(sd.has_value());
        EXPECT((sd.error() == mthread::errc::timed_out));
        EXPECT(mgr.token().requested());
        EXPECT(saw_stop.load(std::memory_order_acquire));
        EXPECT(t.get().has_value());
    }
}

TEST("manager M1 rejects blocking calls on worker threads and allows non-blocking stop") {
    auto mgr = mthread::manager::create({.compute_threads = 2}).value();
    auto t = mgr.run([&] {
        EXPECT(mgr.compute().in_worker());
        EXPECT((mgr.wait_idle_in(5ms).error() == mthread::errc::misuse));
        EXPECT((mgr.close().error() == mthread::errc::misuse));
        EXPECT((mgr.shutdown_in(5ms).error() == mthread::errc::misuse));
        EXPECT((mgr.scope([](mthread::task_scope&) {}).error() == mthread::errc::misuse));
        EXPECT(mgr.stop().has_value());
    });
    EXPECT(t.get().has_value());
    EXPECT(mgr.token().requested());
    EXPECT(mgr.stop().has_value());
}

TEST("manager M1 handles concurrent submitters racing stop and shutdown_in") {
    for (int iter = 0; iter < 5; ++iter) {
        auto mgr = mthread::manager::create({.compute_threads = 4}).value();
        std::atomic<bool> go{false};
        std::atomic<int> accepted{0};
        std::atomic<int> completed{0};
        std::vector<std::thread> submitters;
        submitters.reserve(3);
        for (int s = 0; s < 3; ++s) {
            submitters.emplace_back([&] {
                while (!go.load(std::memory_order_acquire)) {
                    mthread::cpu_yield();
                }
                for (int k = 0; k < 50; ++k) {
                    auto r = mgr.post([&] { completed.fetch_add(1, std::memory_order_relaxed); });
                    if (r.has_value()) {
                        accepted.fetch_add(1, std::memory_order_relaxed);
                    }
                }
            });
        }
        go.store(true, std::memory_order_release);
        std::this_thread::sleep_for(1ms);
        if ((iter % 2) == 0) {
            (void)mgr.shutdown_in(100ms);
        } else {
            (void)mgr.stop();
        }
        for (auto& th : submitters) {
            th.join();
        }
        EXPECT_LE(completed.load(std::memory_order_relaxed),
                  accepted.load(std::memory_order_relaxed));
    }
}

TEST("manager M2 supports blocking pool, topology policy partitioning, and task_class admission") {
    // Pure topology derivation check (independent of host OS pinning permissions).
    {
        const mthread::manager_options opts{
            .compute_threads = 3,
            .blocking_threads = 2,
            .topology = mthread::topology_policy::partition_cores,
        };
        const auto [comp, block] = mthread::resolve_topology_options(opts, 8);
        EXPECT_EQ(comp.affinity, mthread::affinity_policy::round_robin);
        EXPECT_EQ(comp.affinity_offset, std::size_t{0});
        EXPECT_EQ(comp.affinity_count, std::size_t{3});
        EXPECT_EQ(block.affinity, mthread::affinity_policy::round_robin);
        EXPECT_EQ(block.affinity_offset, std::size_t{3});
        EXPECT_EQ(block.affinity_count, std::size_t{5});
    }

    // Without blocking pool, run_blocking fails cleanly with errc::misuse.
    {
        auto mgr = mthread::manager::create({.compute_threads = 1}).value();
        EXPECT_FALSE(mgr.has_blocking());
        auto t = mgr.run_blocking([] { return 1; });
        EXPECT((t.get().error() == mthread::errc::misuse));
        EXPECT(mgr.close().has_value());
    }

    // With blocking pool + topology + per-class concurrency admission.
    auto mgr = mthread::manager::create({
                                            .compute_threads = 2,
                                            .blocking_threads = 2,
                                            .topology = mthread::topology_policy::partition_cores,
                                        })
                   .value();
    EXPECT(mgr.has_blocking());
    EXPECT_EQ(mgr.blocking().threads(), std::size_t{2});

    auto bg_task = mgr.run_blocking([&] {
        EXPECT(mgr.blocking().in_worker());
        EXPECT_FALSE(mgr.compute().in_worker());
        return 55;
    });
    EXPECT_EQ(bg_task.get().value(), 55);

    EXPECT((mgr.add_class(0).error() == mthread::errc::invalid_argument));
    auto cls = mgr.add_class(1).value();
    EXPECT(cls.valid());

    // Foreign manager's task_class is rejected with errc::misuse.
    auto other_mgr = mthread::manager::create({.compute_threads = 1}).value();
    auto foreign_cls = other_mgr.add_class(1).value();
    EXPECT((mgr.try_run(foreign_cls, [] { return 0; }).error() == mthread::errc::misuse));
    EXPECT(other_mgr.close().has_value());

    // Hold sole permit; try_run returns would_block, run_in returns timed_out,
    // and blocking admission from a worker returns misuse.
    mthread::event started;
    mthread::event release;
    auto first = mgr.try_run(cls, [&] {
        started.set();
        (void)release.await();
        return 10;
    });
    REQUIRE(first.has_value());
    EXPECT(started.await().has_value());

    EXPECT((mgr.try_run(cls, [] { return 20; }).error() == mthread::errc::would_block));
    EXPECT((mgr.run_in(10ms, cls, [] { return 20; }).error() == mthread::errc::timed_out));

    auto worker_adm = mgr.run([&] {
        EXPECT((mgr.run_in(5ms, cls, [] { return 0; }).error() == mthread::errc::misuse));
        EXPECT((mgr.try_run(cls, [] { return 0; }).error() == mthread::errc::would_block));
    });
    EXPECT(worker_adm.get().has_value());

    release.set();
    EXPECT_EQ(first->get().value(), 10);

    // Permit is released after first completes.
    auto second = mgr.run(cls, [] { return 30; });
    REQUIRE(second.has_value());
    EXPECT_EQ(second->get().value(), 30);

    // Cancelling a blocked run(cls, ...) via manager::stop() returns errc::cancelled.
    mthread::event hold2_started;
    mthread::event hold2_release;
    auto held = mgr.try_run(cls, [&](const mthread::stop_token& tok) {
        hold2_started.set();
        (void)tok.sleep(mthread::deadline{500ms});
        hold2_release.set();
    });
    REQUIRE(held.has_value());
    EXPECT(hold2_started.await().has_value());
    mthread::event waiter_ready;
    std::atomic<mthread::errc> blocked_err{mthread::errc::ok};
    std::thread waiter([&] {
        waiter_ready.set();
        auto r = mgr.run_in(500ms, cls, [] { return 1; });
        if (!r) {
            blocked_err.store(r.error().code(), std::memory_order_release);
        }
    });
    EXPECT(waiter_ready.await().has_value());
    std::this_thread::sleep_for(10ms);
    EXPECT(mgr.stop().has_value());
    waiter.join();
    EXPECT_EQ(blocked_err.load(std::memory_order_acquire), mthread::errc::cancelled);
    EXPECT(held->get().has_value());
}

TEST("manager partition_cores preserves explicit per-pool affinity") {
    const mthread::manager_options opts{
        .compute_threads = 2,
        .compute =
            {
                .affinity = mthread::affinity_policy::round_robin,
                .affinity_offset = 1,
                .affinity_count = 2,
            },
        .blocking_threads = 2,
        .topology = mthread::topology_policy::partition_cores,
    };
    const auto [comp, block] = mthread::resolve_topology_options(opts, 8);
    // Compute keeps explicit user configuration; blocking still gets partitioned.
    EXPECT_EQ(comp.affinity, mthread::affinity_policy::round_robin);
    EXPECT_EQ(comp.affinity_offset, std::size_t{1});
    EXPECT_EQ(comp.affinity_count, std::size_t{2});
    EXPECT_EQ(block.affinity, mthread::affinity_policy::round_robin);
    EXPECT_EQ(block.affinity_offset, std::size_t{2});
    EXPECT_EQ(block.affinity_count, std::size_t{6});
}

#if MTHREAD_ENABLE_CORO
TEST("manager M4 supports run(co_task), priority, strand, async_scope, and deferred worker stop") {
    auto wait_ev = [](mthread::async_event& e) -> mthread::co_task<void> {
        co_return co_await e.await();
    };
    auto mgr = mthread::manager::create({.compute_threads = 2}).value();
    auto high = mgr.run(mthread::priority::high,
                        []() -> mthread::co_task<int> { co_return mthread::ok(42); }());
    EXPECT_EQ(high.get().value(), 42);

    // task<T>::cancel() propagates into ambient this_coro::stop_token().
    // Pass references as parameters (avoid temporary capturing coroutine lambda UB).
    mthread::async_event cancel_started;
    std::atomic<bool> saw_cancel{false};
    auto cancel_coro = [](mthread::async_event& started,
                          std::atomic<bool>& flag) -> mthread::co_task<void> {
        auto tok = co_await mthread::this_coro::stop_token();
        started.set();
        mthread::async_event never;
        auto r = co_await never.await(tok);
        if (!r && r.error() == mthread::errc::cancelled) {
            flag.store(true, std::memory_order_release);
        }
        co_return mthread::ok();
    };
    auto cancellable = mgr.run(cancel_coro(cancel_started, saw_cancel));
    EXPECT(mthread::sync_wait(wait_ev(cancel_started)).has_value());
    cancellable.cancel();
    EXPECT(cancellable.get().has_value());
    EXPECT(saw_cancel.load(std::memory_order_acquire));

    // strand() serializes work on compute pool.
    auto st = mgr.strand();
    int total = 0;
    auto st_t = st.run([&] { total += 11; });
    EXPECT(st_t.get().has_value());
    EXPECT_EQ(total, 11);

    // Amortized pruning across many short-lived scopes.
    for (int i = 0; i < 32; ++i) {
        auto tmp_sc = mgr.async_scope();
        (void)tmp_sc;
    }

    // Worker-initiated stop() with live coroutine work defers pool stop until external stop().
    mthread::async_event worker_started;
    mthread::async_event let_coro_finish;
    auto live_coro = [](mthread::async_event& started,
                        mthread::async_event& finish_ev) -> mthread::co_task<void> {
        auto tok = co_await mthread::this_coro::stop_token();
        started.set();
        (void)co_await finish_ev.await(tok);
        co_return mthread::ok();
    };
    auto live = mgr.run(live_coro(worker_started, let_coro_finish));
    EXPECT(mthread::sync_wait(wait_ev(worker_started)).has_value());
    auto trigger = mgr.run([&] { EXPECT(mgr.stop().has_value()); });
    EXPECT(trigger.get().has_value());
    EXPECT(mgr.token().requested());
    EXPECT(mgr.stop().has_value());
    EXPECT(live.done());
    (void)live.get();
    EXPECT_EQ(mgr.in_flight(), std::size_t{0});
}

TEST("manager M4 concurrent async_scope() racing stop() leaves zero unjoined scopes") {
    for (int iter = 0; iter < 5; ++iter) {
        auto mgr = mthread::manager::create({.compute_threads = 2}).value();
        std::atomic<bool> go{false};
        std::thread creator([&] {
            while (!go.load(std::memory_order_acquire)) {
                mthread::cpu_yield();
            }
            for (int k = 0; k < 20; ++k) {
                auto sc = mgr.async_scope();
                (void)sc.run([]() -> mthread::co_task<void> {
                    auto tok = co_await mthread::this_coro::stop_token();
                    if (!tok.requested()) {
                        mthread::async_event ev;
                        (void)co_await ev.await(tok);
                    }
                    co_return mthread::ok();
                }());
            }
        });
        go.store(true, std::memory_order_release);
        std::this_thread::sleep_for(1ms);
        EXPECT(mgr.stop().has_value());
        creator.join();
    }
}
#endif

SUITE_END()

#else

SUITE_BEGIN("mthread.manager", "[manager]")

TEST("mthread.manager disabled") {
    EXPECT(true);
}

SUITE_END()

#endif
