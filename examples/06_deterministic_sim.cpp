#include <mthread/macros.hpp>

import std;
import mthread;

using namespace std::chrono_literals;

#if MTHREAD_ENABLE_MANAGER && MTHREAD_ENABLE_CORO
namespace {

mthread::co_task<void> sim_bg_loop(bool& started) {
    auto tok = co_await mthread::this_coro::stop_token();
    started = true;
    mthread::async_event never_set;
    (void)co_await never_set.await(tok);
    co_return mthread::ok();
}

} // namespace
#endif

// NOLINTNEXTLINE(bugprone-exception-escape) -- example reports errors via MTHREAD_REQUIRE
int main() {
    constexpr std::uint64_t k_seed = 0xD00DFEEDULL;

    // 1. Replay identical scheduling trace with a fixed 64-bit seed and faults.
    auto replay = [](std::uint64_t seed) {
        mthread::fault_policy faults{
            .min_delay = 0ms,
            .max_delay = 2ms,
            .drop_rate_ppm = 0,
            .error_rate_ppm = 0,
            .reorder_window = 0,
        };
        auto sched = mthread::sim_scheduler::create(seed, {.faults = faults}).value();
        int total = 0;
        for (int i = 1; i <= 4; ++i) {
            (void)sched.post([&total, i] { total += i; });
        }
        (void)sched.run_until_idle();
        return std::pair{total, sched.trace().size()};
    };

    const auto [sum_a, events_a] = replay(k_seed);
    const auto [sum_b, events_b] = replay(k_seed);
    MTHREAD_REQUIRE(sum_a == sum_b && events_a == events_b);

    // 2. Drive sim_manager with deterministic bounded shutdown (vs. manual sim_scheduler above).
#if MTHREAD_ENABLE_MANAGER
    mthread::sim_manager mgr{k_seed};
    auto cls = mgr.add_class(1).value();
    auto t1 = mgr.run(cls, [] { return 42; }).value();
    auto t2 = mgr.run_after(20ms, [] { return 99; });
#if MTHREAD_ENABLE_CORO
    bool started = false;
    auto sc = mgr.async_scope();
    MTHREAD_REQUIRE(sc.run(sim_bg_loop(started)).has_value());
    auto sd = mgr.shutdown_in(10ms);
    MTHREAD_REQUIRE(started && sc.active() == 0);
    std::println("[06] sum={} replay_match={} events={} t1={} t2_cancelled={} scope_drained=true "
                 "shutdown_timed_out={}",
                 sum_a, (sum_a == sum_b && events_a == events_b), events_a, t1.get().value(),
                 !t2.get().has_value(), !sd.has_value());
#else
    auto sd = mgr.shutdown_in(10ms);
    std::println("[06] sum={} replay_match={} events={} t1={} t2_cancelled={} "
                 "shutdown_timed_out={}",
                 sum_a, (sum_a == sum_b && events_a == events_b), events_a, t1.get().value(),
                 !t2.get().has_value(), !sd.has_value());
#endif
#else
    std::println("[06] sum={} replay_match={} events={}", sum_a,
                 (sum_a == sum_b && events_a == events_b), events_a);
#endif
    return 0;
}
