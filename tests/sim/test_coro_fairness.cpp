#include <mthread/macros.hpp>

import std;
import mthread;

using namespace std::chrono_literals;

#if MTHREAD_ENABLE_SIM && MTHREAD_ENABLE_CORO && MTHREAD_ENABLE_MANAGER

namespace {

std::vector<int> run_fairness_trial(std::uint64_t seed) {
    mthread::sim_manager mgr{seed};
    auto st_a = mgr.strand();
    auto st_b = mgr.strand();
    std::vector<int> order;

    auto sc = mgr.async_scope();
    auto loop_strand = [&](mthread::strand& st, int id) -> mthread::co_task<void> {
        for (int i = 0; i < 6; ++i) {
            co_await st.schedule();
            order.push_back(id);
        }
        co_return mthread::ok();
    };
    MTHREAD_REQUIRE(sc.run(loop_strand(st_a, 1)).has_value());
    MTHREAD_REQUIRE(sc.run(loop_strand(st_b, 2)).has_value());
    MTHREAD_REQUIRE(mgr.close().has_value());
    MTHREAD_REQUIRE(order.size() == 12);
    MTHREAD_REQUIRE(sc.active() == 0);
    return order;
}

void run_virtual_timeout_race(std::uint64_t seed) {
    mthread::sim_manager mgr{seed};
    mthread::async_event ev;
    std::atomic<bool> saw_timeout{false};
    auto waiter = [&]() -> mthread::co_task<void> {
        auto r = co_await ev.await_in(mthread::deadline{mthread::time_point{} + 10ms});
        if (!r && r.error() == mthread::errc::timed_out) {
            saw_timeout.store(true, std::memory_order_release);
        }
        co_return mthread::ok();
    };
    auto t = mgr.run(waiter());
    MTHREAD_REQUIRE(mgr.run_until_idle().has_value());
    MTHREAD_REQUIRE(t.done());
    MTHREAD_REQUIRE(t.get().has_value());
    MTHREAD_REQUIRE(saw_timeout.load(std::memory_order_acquire));
    MTHREAD_REQUIRE(mgr.clock().now() == mthread::time_point{} + 10ms);
    MTHREAD_REQUIRE(mgr.close().has_value());
}

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape) -- deterministic CI fairness binary
int main() {
    for (std::uint64_t seed = 1; seed <= 200; ++seed) {
        const auto a = run_fairness_trial(seed);
        const auto b = run_fairness_trial(seed);
        MTHREAD_REQUIRE(a == b);
        run_virtual_timeout_race(seed);
    }
    std::println("coro_fairness: 200 deterministic seeds passed");
    return 0;
}

#else

// NOLINTNEXTLINE(bugprone-exception-escape) -- skipped binary entrypoint
int main() {
    std::println("coro_fairness: skipped (requires SIM, CORO, and MANAGER)");
    return 0;
}

#endif
