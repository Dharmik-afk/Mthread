#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mtest;

#if MTHREAD_ENABLE_SIM && MTHREAD_ENABLE_MANAGER

using namespace std::chrono_literals;

SUITE_BEGIN("mthread.sim.manager_parity", "[sim][manager]")

TEST("sim_manager M3 matches manual sim_scheduler tracking, admission, and shutdown") {
    constexpr std::uint64_t k_seed = 0x51A70001ULL;

    // 1. Driven through sim_manager.
    std::vector<int> mgr_values;
    mthread::sim_manager mgr{k_seed};
    auto cls = mgr.add_class(1).value();
    EXPECT_EQ(mgr.in_flight(), std::size_t{0});

    auto a = mgr.run(cls, [&] {
        mgr_values.push_back(1);
        return 10;
    });
    REQUIRE(a.has_value());
    auto blocked = mgr.try_run(cls, [&] {
        mgr_values.push_back(2);
        return 20;
    });
    EXPECT_FALSE(blocked.has_value());
    EXPECT((blocked.error() == mthread::errc::would_block));
    EXPECT_EQ(mgr.in_flight(), std::size_t{1});

    // Bounded run_in waits deterministically for `a` to release the permit.
    auto b = mgr.run_in(20ms, cls, [&] {
        mgr_values.push_back(2);
        return 20;
    });
    REQUIRE(b.has_value());
    EXPECT_EQ(a->get().value(), 10);
    EXPECT_EQ(b->get().value(), 20);
    EXPECT_EQ(mgr.in_flight(), std::size_t{0});

    // Cross-manager sim_task_class is rejected with errc::misuse.
    mthread::sim_manager other{k_seed + 1};
    auto foreign = other.try_run(cls, [] { return 1; });
    EXPECT_FALSE(foreign.has_value());
    EXPECT((foreign.error() == mthread::errc::misuse));

    // Escape hatch submission shares the same sim_scheduler and sim_clock.
    // Decision #16: wait_idle() tracks only sim_manager submissions, not escape-hatch work;
    // close() drains escape-hatch tasks afterward.
    EXPECT(mgr.scheduler().post([&] { mgr_values.push_back(3); }).has_value());
    EXPECT(mgr.wait_idle().has_value());
    EXPECT_EQ(mgr_values.size(), std::size_t{2});

    // 2. Manual equivalent using public sim_scheduler + stop_source + counter/permit.
    std::vector<int> manual_values;
    auto sched = mthread::sim_scheduler::create(k_seed).value();
    mthread::stop_source root_stop;
    std::size_t in_use = 0;
    std::size_t in_flight = 0;

    auto manual_a = sched.run([&] {
        ++in_use;
        ++in_flight;
        manual_values.push_back(1);
        --in_flight;
        --in_use;
        return 10;
    });
    (void)root_stop;
    EXPECT_EQ(manual_a.get().value(), 10);
    EXPECT_EQ(in_use, std::size_t{0});
    auto manual_b = sched.run([&] {
        manual_values.push_back(2);
        return 20;
    });
    EXPECT_EQ(manual_b.get().value(), 20);
    EXPECT(sched.post([&] { manual_values.push_back(3); }).has_value());
    EXPECT(sched.run_until_idle().has_value());

    EXPECT(mgr.close().has_value());
    EXPECT((mgr_values == manual_values));
    EXPECT((mgr.post([] {}).error() == mthread::errc::closed));
}

TEST("sim_manager shutdown_in drains inside budget and forces stop past deadline") {
    // Graceful drain path: task at 10ms finishes within 25ms budget.
    mthread::sim_manager graceful{101};
    bool finished = false;
    auto t_ok = graceful.run_after(10ms, [&] { finished = true; });
    auto r_ok = graceful.shutdown_in(25ms);
    EXPECT(r_ok.has_value());
    EXPECT(finished);
    EXPECT(t_ok.get().has_value());
    EXPECT_FALSE(graceful.token().requested());
    EXPECT_EQ(graceful.in_flight(), std::size_t{0});

    // Forced timeout path: task at 50ms exceeds 15ms budget -> root_stop + errc::timed_out.
    mthread::sim_manager forced{102};
    bool late_ran = false;
    auto t_late = forced.run_after(50ms, [&] { late_ran = true; });
    auto r_to = forced.shutdown_in(15ms);
    EXPECT_FALSE(r_to.has_value());
    EXPECT((r_to.error() == mthread::errc::timed_out));
    EXPECT_FALSE(late_ran);
    EXPECT(forced.token().requested());
    EXPECT_EQ(forced.clock().now(), mthread::time_point{} + 15ms);
    EXPECT((t_late.get().error() == mthread::errc::cancelled));
    EXPECT_EQ(forced.in_flight(), std::size_t{0});

    // Re-entrant wait_idle / shutdown_in from inside a running task returns errc::misuse.
    mthread::sim_manager reent{103};
    mthread::result<void> wi_err = mthread::ok();
    mthread::result<void> sd_err = mthread::ok();
    auto tr = reent.run([&] {
        wi_err = reent.wait_idle();
        sd_err = reent.shutdown_in(10ms);
    });
    EXPECT(tr.get().has_value());
    EXPECT((wi_err.error() == mthread::errc::misuse));
    EXPECT((sd_err.error() == mthread::errc::misuse));
}

TEST("sim_manager supports adopted sim_scheduler and run_every never blocks wait_idle") {
    auto adopted = mthread::sim_scheduler::create(202).value();
    auto mgr_res = mthread::sim_manager::create(std::move(adopted));
    REQUIRE(mgr_res.has_value());
    auto mgr = std::move(*mgr_res);

    int ticks = 0;
    auto rep = mgr.run_every(5ms, [&] { ++ticks; });
    auto one = mgr.run_after(12ms, [] { return 7; });
    EXPECT(mgr.wait_idle().has_value());
    EXPECT_EQ(one.get().value(), 7);
    EXPECT_EQ(ticks, 2);
    EXPECT(mgr.stop().has_value());
    EXPECT(mgr.token().requested());
    EXPECT((rep.get().error() == mthread::errc::cancelled));
    EXPECT_EQ(mgr.in_flight(), std::size_t{0});

    // Non-coro wrapper links root_stop, and run_in saturates huge durations safely.
    mthread::sim_manager stop_mgr{303};
    bool saw_root_stop = false;
    auto st_task = stop_mgr.run([&](const mthread::stop_token& tok) {
        (void)stop_mgr.stop();
        saw_root_stop = tok.requested();
    });
    EXPECT(st_task.get().has_value());
    EXPECT(saw_root_stop);

    mthread::sim_manager sat_mgr{404};
    auto cls = sat_mgr.add_class(1).value();
    auto sat_res = sat_mgr.run_in(std::chrono::seconds::max(), cls, [] { return 11; });
    REQUIRE(sat_res.has_value());
    EXPECT_EQ(sat_res->get().value(), 11);
    EXPECT(sat_mgr.close().has_value());
}

SUITE_END()

#endif
