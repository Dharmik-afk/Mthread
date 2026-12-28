import std;
import mthread;

using namespace std::chrono_literals;

// NOLINTNEXTLINE(bugprone-exception-escape) -- example entry point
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

    // 2. Drive sim_manager with deterministic bounded shutdown (vs. manual sim_scheduler above).
#if MTHREAD_ENABLE_MANAGER
    mthread::sim_manager mgr{k_seed};
    auto cls = mgr.add_class(1).value();
    auto t1 = mgr.run(cls, [] { return 42; }).value();
    auto t2 = mgr.run_after(20ms, [] { return 99; });
    auto sd = mgr.shutdown_in(10ms);
    std::cout << "sim: sum=" << sum_a
              << " replay_match=" << (sum_a == sum_b && events_a == events_b)
              << " events=" << events_a << " t1=" << t1.get().value()
              << " t2_cancelled=" << (!t2.get().has_value())
              << " shutdown_timed_out=" << (!sd.has_value()) << '\n';
#else
    std::cout << "sim: sum=" << sum_a
              << " replay_match=" << (sum_a == sum_b && events_a == events_b)
              << " events=" << events_a << '\n';
#endif
    return 0;
}
