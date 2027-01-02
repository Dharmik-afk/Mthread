#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mtest;

#if MTHREAD_ENABLE_SIM

using namespace std::chrono_literals;

SUITE_BEGIN("mthread.sim", "[sim]")

TEST("sim_clock starts at epoch zero and saturates cleanly") {
    EXPECT_GT(mthread::abi::sim_abi_version(), 0);

    mthread::sim_clock clk;
    EXPECT_EQ(clk.now(), mthread::time_point{});
    clk.advance(-5ms);
    EXPECT_EQ(clk.now(), mthread::time_point{});
    clk.advance(10ms);
    EXPECT_EQ(clk.now(), mthread::time_point{} + 10ms);
    clk.advance_to(mthread::time_point{} + 5ms);
    EXPECT_EQ(clk.now(), mthread::time_point{} + 10ms);
    clk.advance_to(mthread::time_point{} + 25ms);
    EXPECT_EQ(clk.now(), mthread::time_point{} + 25ms);
    clk.advance(mthread::duration::max());
    EXPECT_EQ(clk.now(), mthread::time_point::max());
}

TEST("same seed produces bit-identical trace and different seeds reorder ready tasks") {
    auto run_scenario = [](std::uint64_t seed) {
        auto sched = mthread::sim_scheduler::create(seed).value();
        std::vector<int> order;
        for (int i = 0; i < 8; ++i) {
            auto r = sched.post([&order, i] { order.push_back(i); });
            EXPECT(r.has_value());
        }
        auto idle = sched.run_until_idle();
        EXPECT(idle.has_value());
        return std::pair{order, sched.trace()};
    };

    const auto [order_a, trace_a] = run_scenario(0xC0FFEE1234ULL);
    const auto [order_b, trace_b] = run_scenario(0xC0FFEE1234ULL);
    EXPECT((order_a == order_b));
    EXPECT((trace_a == trace_b));

    bool saw_difference = false;
    for (std::uint64_t s = 1; s <= 16; ++s) {
        const auto [order_c, trace_c] = run_scenario(s);
        (void)trace_c;
        if (order_c != order_a) {
            saw_difference = true;
            break;
        }
    }
    EXPECT(saw_difference);
}

TEST("sim_task handles values, errors, cancel, try_get, and re-entrant misuse") {
    auto sched = mthread::sim_scheduler::create(42).value();
    auto t_val = sched.run(mthread::priority::high, [](int a, int b) { return a + b; }, 19, 23);
    EXPECT_FALSE(t_val.done());
    auto pre = t_val.try_get();
    EXPECT_FALSE(pre.has_value());
    EXPECT((pre.error() == mthread::errc::would_block));
    EXPECT_EQ(t_val.get().value(), 42);
    auto second = t_val.get();
    EXPECT_FALSE(second.has_value());
    EXPECT((second.error() == mthread::errc::misuse));

    auto t_err =
        sched.run([]() -> mthread::result<int> { return mthread::fail(mthread::errc::misuse); });
    auto err_res = t_err.get();
    EXPECT_FALSE(err_res.has_value());
    EXPECT((err_res.error() == mthread::errc::misuse));

    auto t_cancel = sched.run([] { return 99; });
    t_cancel.cancel();
    auto c_res = t_cancel.get();
    EXPECT_FALSE(c_res.has_value());
    EXPECT((c_res.error() == mthread::errc::cancelled));

    auto t_failed = mthread::sim_task<int>::failed(mthread::errc::closed);
    EXPECT(t_failed.done());
    EXPECT((t_failed.get().error() == mthread::errc::closed));

    // Re-entrant get() on own task returns errc::misuse instead of deadlocking.
    mthread::result<void> reentrant_err = mthread::ok();
    mthread::sim_task<void>* self_ptr = nullptr;
    auto t_self = sched.run([&] { reentrant_err = self_ptr->get(); });
    self_ptr = &t_self;
    EXPECT(sched.run_until_idle().has_value());
    EXPECT_FALSE(reentrant_err.has_value());
    EXPECT((reentrant_err.error() == mthread::errc::misuse));
    EXPECT(t_self.get().has_value());
}

TEST("timers, repeating tasks, run_until_idle, run_for, and close work deterministically") {
    auto sched = mthread::sim_scheduler::create(7).value();
    int fired = 0;
    auto t_after = sched.run_after(15ms, [&] {
        ++fired;
        return sched.clock().now() - mthread::time_point{};
    });

    int ticks = 0;
    auto t_rep = sched.run_every(10ms, [&]() -> mthread::result<void> {
        ++ticks;
        if (ticks >= 3) {
            return mthread::fail(mthread::errc::cancelled);
        }
        return mthread::ok();
    });

    // run_until_idle drains non-repeating work without looping forever on run_every.
    EXPECT(sched.run_until_idle().has_value());
    EXPECT_EQ(fired, 1);
    EXPECT_EQ(t_after.get().value(), 15ms);
    EXPECT_EQ(ticks, 1);

    EXPECT(sched.run_for(50ms).has_value());
    EXPECT_EQ(ticks, 3);
    EXPECT(t_rep.done());
    EXPECT((t_rep.get().error() == mthread::errc::cancelled));

    // Close drains non-repeating work and cancels repeating registrations.
    int drained = 0;
    auto t_live = sched.run_every(5ms, [&] { ++ticks; });
    auto t_drain = sched.run_after(10ms, [&] { drained = 77; });
    EXPECT(sched.close().has_value());
    EXPECT_EQ(drained, 77);
    EXPECT(t_drain.get().has_value());
    EXPECT((t_live.get().error() == mthread::errc::cancelled));
    EXPECT((sched.post([] {}).error() == mthread::errc::closed));
}

TEST("fault_policy validates rates and deterministically injects delay, drop, and error") {
    mthread::fault_policy bad_drop{.drop_rate_ppm = mthread::max_fault_rate_ppm + 1};
    EXPECT((mthread::validate_fault_policy(bad_drop).error() == mthread::errc::invalid_argument));
    mthread::fault_policy bad_err{.injected_error = mthread::errc::ok};
    EXPECT((mthread::validate_fault_policy(bad_err).error() == mthread::errc::invalid_argument));
    mthread::fault_policy bad_delay{.min_delay = 10ms, .max_delay = 5ms};
    EXPECT((mthread::validate_fault_policy(bad_delay).error() == mthread::errc::invalid_argument));

    // 100% drop rate cancels tasks and emits fault_dropped trace events.
    auto sched_drop = mthread::sim_scheduler::create(
                          11, {.faults = {.min_delay = 5ms,
                                          .max_delay = 5ms,
                                          .drop_rate_ppm = mthread::max_fault_rate_ppm}})
                          .value();
    bool ran = false;
    auto td = sched_drop.run([&] { ran = true; });
    EXPECT((td.get().error() == mthread::errc::cancelled));
    EXPECT_FALSE(ran);
    EXPECT_EQ(sched_drop.clock().now(), mthread::time_point{} + 5ms);
    bool saw_drop = std::ranges::any_of(sched_drop.trace(), [](const mthread::sim_trace_event& e) {
        return e.kind == mthread::sim_trace_kind::fault_dropped;
    });
    EXPECT(saw_drop);

    // 100% error injection fails with configured errc.
    auto sched_err = mthread::sim_scheduler::create(
                         12, {.faults = {.error_rate_ppm = mthread::max_fault_rate_ppm,
                                         .injected_error = mthread::errc::timed_out}})
                         .value();
    auto te = sched_err.run([] { return 1; });
    EXPECT((te.get().error() == mthread::errc::timed_out));
    bool saw_err = std::ranges::any_of(sched_err.trace(), [](const mthread::sim_trace_event& e) {
        return e.kind == mthread::sim_trace_kind::fault_injected &&
               e.err == mthread::errc::timed_out;
    });
    EXPECT(saw_err);

    // reorder_window = 1 preserves strict FIFO order.
    auto sched_fifo = mthread::sim_scheduler::create(99, {.faults = {.reorder_window = 1}}).value();
    std::vector<int> fifo_out;
    for (int i = 0; i < 6; ++i) {
        EXPECT(sched_fifo.post([&fifo_out, i] { fifo_out.push_back(i); }).has_value());
    }
    EXPECT(sched_fifo.run_until_idle().has_value());
    EXPECT((fifo_out == std::vector<int>{0, 1, 2, 3, 4, 5}));

    // Trace sequence numbers are strictly contiguous starting at 1.
    std::uint64_t expected_seq = 1;
    for (const auto& ev : sched_fifo.trace()) {
        EXPECT_EQ(ev.seq, expected_seq++);
    }

    // Calling stop() from inside a running task cancels remaining queued work.
    auto sched_self =
        mthread::sim_scheduler::create(123, {.faults = {.reorder_window = 1}}).value();
    bool second_ran = false;
    EXPECT(sched_self.post([&] { (void)sched_self.stop(); }).has_value());
    EXPECT(sched_self.post([&] { second_ran = true; }).has_value());
    EXPECT(sched_self.run_until_idle().has_value());
    EXPECT_FALSE(second_ran);
}

SUITE_END()

#endif
