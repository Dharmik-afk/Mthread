#include <mthread/macros.hpp>

import std;
import mthread;

using namespace std::chrono_literals;

namespace {

std::vector<mthread::sim_trace_event> run_cancel_close_schedule(std::uint64_t seed,
                                                                bool record_trace) {
    mthread::fault_policy faults{
        .min_delay = 0ms,
        .max_delay = 3ms,
        .drop_rate_ppm = 150'000U,
        .error_rate_ppm = 100'000U,
        .injected_error = mthread::errc::resource_exhausted,
        .reorder_window = static_cast<std::size_t>(seed % 4U),
    };
    auto sched = mthread::sim_scheduler::create(seed,
                                                {
                                                    .faults = faults,
                                                    .trace_enabled = record_trace,
                                                })
                     .value();

    int completed = 0;
    std::vector<mthread::sim_task<int>> tasks;
    tasks.reserve(8);
    for (int i = 0; i < 8; ++i) {
        const auto prio = static_cast<mthread::priority>(static_cast<std::size_t>(i) % 3U);
        auto delay = std::chrono::milliseconds{
            static_cast<int>((seed + static_cast<std::uint64_t>(i)) % 7U)};
        if (i % 2 == 0) {
            tasks.push_back(sched.run(prio, [&completed, i] {
                ++completed;
                return i;
            }));
        } else {
            tasks.push_back(sched.run_after(delay, [&completed, i] {
                ++completed;
                return i;
            }));
        }
    }

    // Cancel a seed-selected subset before stepping.
    for (std::size_t i = 0; i < tasks.size(); ++i) {
        if (((seed >> i) & 1U) != 0U) {
            tasks[i].cancel();
        }
    }

    const bool do_stop = (seed & 1U) != 0U;
    if (do_stop) {
        MTHREAD_REQUIRE(sched.step() || sched.pending_count() == 0);
        MTHREAD_REQUIRE(sched.stop().has_value());
    } else {
        MTHREAD_REQUIRE(sched.close().has_value());
    }

    for (auto& t : tasks) {
        MTHREAD_REQUIRE(t.done());
        auto r = t.get();
        if (!r) {
            MTHREAD_REQUIRE(r.error() == mthread::errc::cancelled ||
                            r.error() == mthread::errc::resource_exhausted);
        }
    }
    MTHREAD_REQUIRE(sched.pending_count() == 0);
    return sched.trace();
}

#if MTHREAD_ENABLE_MANAGER
void run_manager_shutdown_race(std::uint64_t seed) {
    mthread::fault_policy faults{
        .min_delay = 0ms,
        .max_delay = 4ms,
        .drop_rate_ppm = 100'000U,
        .error_rate_ppm = 50'000U,
        .injected_error = mthread::errc::resource_exhausted,
        .reorder_window = static_cast<std::size_t>(seed % 3U),
    };
    mthread::sim_manager mgr{{
        .seed = seed,
        .faults = faults,
        .trace_enabled = false,
    }};
    auto cls = mgr.add_class(2).value();
    std::vector<mthread::sim_task<int>> tasks;
    tasks.reserve(6);

    auto rep = mgr.run_every(2ms, [] {});
    for (int i = 0; i < 4; ++i) {
        const auto delay = std::chrono::milliseconds{
            static_cast<int>((seed + static_cast<std::uint64_t>(i)) % 10U)};
        tasks.push_back(mgr.run_after(delay, [i] { return i; }));
    }
    for (int i = 0; i < 2; ++i) {
        auto r = mgr.try_run(cls, [i] { return 100 + i; });
        if (r) {
            tasks.push_back(std::move(*r));
        }
    }

#if MTHREAD_ENABLE_CORO
    auto sc = mgr.async_scope();
    const auto mode = seed % 3U;
    if (mode == 0U) {
        // close() drains scopes without requesting root_stop, so use a terminating coroutine.
        auto sc_res = sc.run([]() -> mthread::co_task<void> { co_return mthread::ok(); }());
        (void)sc_res;
    } else {
        auto sc_res = sc.run([]() -> mthread::co_task<void> {
            auto tok = co_await mthread::this_coro::stop_token();
            if (!tok.requested()) {
                mthread::async_event ev;
                (void)co_await ev.await(tok);
            }
            co_return mthread::ok();
        }());
        (void)sc_res;
    }
    auto coro_task = mgr.run([]() -> mthread::co_task<int> { co_return mthread::ok(7); }());
    tasks.push_back(std::move(coro_task));
#else
    const auto mode = seed % 3U;
#endif
    if (mode == 0U) {
        MTHREAD_REQUIRE(mgr.close().has_value());
        MTHREAD_REQUIRE(mgr.in_flight() == 0);
    } else if (mode == 1U) {
        MTHREAD_REQUIRE(mgr.stop().has_value());
        MTHREAD_REQUIRE(mgr.token().requested());
        MTHREAD_REQUIRE(mgr.in_flight() == 0);
    } else {
        const auto budget = std::chrono::milliseconds{static_cast<int>(seed % 12U)};
        auto res = mgr.shutdown_in(budget);
        if (res) {
            MTHREAD_REQUIRE(!mgr.token().requested());
        } else {
            MTHREAD_REQUIRE(res.error() == mthread::errc::timed_out);
            MTHREAD_REQUIRE(mgr.token().requested());
        }
        MTHREAD_REQUIRE(mgr.in_flight() == 0);
    }

    for (auto& t : tasks) {
        MTHREAD_REQUIRE(t.done());
        (void)t.get();
    }
    MTHREAD_REQUIRE(rep.done());
    (void)rep.get();
    MTHREAD_REQUIRE(mgr.in_flight() == 0);
}
#endif

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape) -- deterministic CI sweep binary
int main(int argc, char** argv) {
    std::uint64_t count = 10'000;
    std::uint64_t start_seed = 1;
    if (argc >= 2) {
        count = std::strtoull(argv[1], nullptr, 10);
    }
    if (argc >= 3) {
        start_seed = std::strtoull(argv[2], nullptr, 10);
    }

    for (std::uint64_t i = 0; i < count; ++i) {
        const std::uint64_t seed = start_seed + i;
        const bool check_replay = (i % 100U) == 0U;
        auto trace_a = run_cancel_close_schedule(seed, check_replay);
        if (check_replay) {
            auto trace_b = run_cancel_close_schedule(seed, true);
            MTHREAD_REQUIRE(trace_a == trace_b);
        }
#if MTHREAD_ENABLE_MANAGER
        run_manager_shutdown_race(seed);
#endif
    }

    std::cout << "sim_sweep: " << count << " seeds passed\n";
    return 0;
}
