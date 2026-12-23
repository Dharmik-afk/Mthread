#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mtest;

using namespace std::chrono_literals;

namespace {

struct non_default_result {
    explicit non_default_result(int v) noexcept : value(v) {}
    int value;
};

} // namespace

SUITE_BEGIN("mthread.exec", "[exec]")

TEST("standalone run supports cooperative stop, repeated wait, move-only and non-default types") {
    auto t = mthread::run(
        [](const mthread::stop_token& stop, int x) -> mthread::result<int> {
            if (!stop.sleep(10ms)) {
                return mthread::fail(mthread::errc::cancelled);
            }
            return mthread::ok(x * 2);
        },
        21);

    auto r1 = t.wait({.timeout = 500ms});
    auto r2 = t.wait();
    REQUIRE(r1.has_value());
    EXPECT_EQ(*r1, 42);
    REQUIRE(r2.has_value());
    EXPECT_EQ(*r2, 42);
    EXPECT((t.state() == mthread::task_state::done));

    // Move-only callable, move-only argument, move-only return value.
    auto mv_task = mthread::run(
        [capture = std::make_unique<int>(10)](std::unique_ptr<int> arg) -> std::unique_ptr<int> {
            return std::make_unique<int>(*capture + *arg);
        },
        std::make_unique<int>(32));
    auto mv_res = mv_task.wait();
    REQUIRE(mv_res.has_value());
    EXPECT_EQ(**mv_res, 42);

    // Second wait on move-only task returns misuse instead of moved-from nullptr.
    auto mv_res2 = mv_task.wait();
    EXPECT(!mv_res2 && mv_res2.error() == mthread::errc::misuse);

    // Non-default-constructible return type.
    auto nd_task = mthread::run([] { return non_default_result{77}; });
    auto nd_res = nd_task.wait();
    REQUIRE(nd_res.has_value());
    EXPECT_EQ(nd_res->value, 77);

    // Large capture exceeding SBO (heap fallback).
    std::array<int, 32> big{};
    big[0] = 5;
    big[31] = 6;
    auto big_task = mthread::run([big] { return big[0] + big[31]; });
    EXPECT_EQ(big_task.wait().value(), 11);

    // Dropping standalone task cancels and joins on scope exit.
    std::atomic<bool> cleaned_up{false};
    {
        auto scoped = mthread::run([&](const mthread::stop_token& stop) {
            while (!stop.requested()) {
                std::this_thread::sleep_for(2ms);
            }
            cleaned_up.store(true, std::memory_order_release);
        });
        std::this_thread::sleep_for(5ms);
    }
    EXPECT(cleaned_up.load(std::memory_order_acquire));

#if !MTHREAD_NO_EXCEPTIONS
    auto ex_task = mthread::run(
        []() -> int { throw mthread::error_exception{mthread::errc::invalid_argument}; });
    auto ex_res = ex_task.wait();
    EXPECT(!ex_res && ex_res.error() == mthread::errc::invalid_argument);
    EXPECT((ex_task.state() == mthread::task_state::failed));
#endif
}

TEST("worker_pool runs priority tasks, run_after, run_at, run_every, close and misuse detection") {
    auto bad_pool = mthread::workers(0);
    EXPECT(!bad_pool && bad_pool.error() == mthread::errc::invalid_argument);

    auto pool_res = mthread::workers(2);
    REQUIRE(pool_res.has_value());
    const auto& pool = *pool_res;
    EXPECT((pool.state() == mthread::pool_state::open));

    auto hi = pool.run(mthread::priority::high, [] { return 10; });
    REQUIRE(hi.has_value());
    EXPECT_EQ(hi->wait().value_or(0), 10);

    auto delayed = pool.run_after(15ms, [] { return 99; });
    REQUIRE(delayed.has_value());
    EXPECT_EQ(delayed->wait().value_or(0), 99);

    auto past = pool.run_at(mthread::clock::now() - 5ms, [] { return 7; });
    REQUIRE(past.has_value());
    EXPECT_EQ(past->wait().value_or(0), 7);

    auto bad_repeat = pool.run_every(-1ms, [] {});
    EXPECT(!bad_repeat && bad_repeat.error() == mthread::errc::invalid_argument);

    // Repeating task must stay non-final across ticks until stopped.
    std::atomic<int> ticks{0};
    auto ticker =
        pool.run_every(8ms, [&](const mthread::stop_token& stop) -> mthread::result<void> {
            if (auto c = stop.check(); !c) {
                return c;
            }
            ticks.fetch_add(1, std::memory_order_relaxed);
            return mthread::ok();
        });
    REQUIRE(ticker.has_value());

    // Wait briefly before stopping: wait() must time out, NOT spuriously observe task_state::done.
    auto mid_wait = ticker->wait({.timeout = 20ms});
    EXPECT(!mid_wait && mid_wait.error() == mthread::errc::timed_out);
    EXPECT_GE(ticks.load(std::memory_order_relaxed), 1);

    ticker->stop();
    auto tick_end = ticker->wait();
    EXPECT(!tick_end && tick_end.error() == mthread::errc::cancelled);
    EXPECT((ticker->state() == mthread::task_state::cancelled));

    // Calling close() from inside a pool task raises misuse.
    auto bad_close = pool.run([pool]() { return pool.close(); });
    REQUIRE(bad_close.has_value());
    auto bad_res = bad_close->wait();
    EXPECT(!bad_res && bad_res.error() == mthread::errc::misuse);

    // Self-wait from inside a pool task raises misuse.
    {
        auto gate_lk = mthread::make_lock();
        auto gate_guard = gate_lk.hold().value();
        mthread::result<mthread::task<void>> self_task = mthread::fail(mthread::errc::closed);
        self_task = pool.run([&]() -> mthread::result<void> {
            auto g = gate_lk.hold();
            if (!g) {
                return mthread::fail(g.error());
            }
            return self_task->wait();
        });
        REQUIRE(self_task.has_value());
        gate_guard.release();
        auto self_res = self_task->wait();
        EXPECT(!self_res && self_res.error() == mthread::errc::misuse);
    }

    EXPECT(pool.close().has_value());
    EXPECT((pool.state() == mthread::pool_state::closed));
    EXPECT((pool.run([] { return 1; }).error() == mthread::errc::closed));
}

TEST("worker_pool priority aging promotes long-waiting low priority tasks and stop cancels") {
    auto pool = mthread::workers(1).value();

    // Block the single worker briefly while enqueuing low vs normal tasks.
    auto gate = mthread::make_event();
    auto blocker = pool.run([&] { (void)gate.wait(); });
    REQUIRE(blocker.has_value());

    std::vector<int> order;
    mthread::lock order_lk;

    auto t_low = pool.run(mthread::priority::low, [&] {
        auto g = order_lk.hold();
        order.push_back(1);
    });
    // Wait past age_step_2 (250ms) so low ages to high before releasing gate.
    std::this_thread::sleep_for(270ms);

    auto t_norm = pool.run(mthread::priority::normal, [&] {
        auto g = order_lk.hold();
        order.push_back(2);
    });
    REQUIRE(t_low && t_norm);

    gate.set();
    EXPECT(t_low->wait().has_value());
    EXPECT(t_norm->wait().has_value());
    REQUIRE_EQ(order.size(), std::size_t{2});
    EXPECT_EQ(order[0], 1);
    EXPECT_EQ(order[1], 2);

    // Immediate stop() cancels queued/scheduled work cleanly.
    auto gate2 = mthread::make_event();
    auto running_blocker =
        pool.run([&](mthread::stop_token stop) { (void)gate2.wait({.stop = std::move(stop)}); });
    auto future_task = pool.run_after(10s, [] { return 1; });
    REQUIRE(running_blocker && future_task);
    std::this_thread::sleep_for(10ms);

    EXPECT(pool.stop().has_value());
    EXPECT((pool.state() == mthread::pool_state::closed));
    EXPECT((future_task->state() == mthread::task_state::cancelled));
}

TEST("worker_pool cleans up workers on RAII handle drop without explicit close") {
    std::atomic<int> done_count{0};
    {
        auto pool = mthread::workers(2).value();
        auto t = pool.run([&done_count] {
            std::this_thread::sleep_for(10ms);
            done_count.fetch_add(1, std::memory_order_relaxed);
        });
        REQUIRE(t.has_value());
    }
    EXPECT_EQ(done_count.load(std::memory_order_relaxed), 1);
}

TEST("dropping standalone task joins thread and finishes capture destruction before return") {
    struct capture_guard {
        std::atomic<bool>* flag;
        explicit capture_guard(std::atomic<bool>* f) noexcept : flag(f) {}
        capture_guard(const capture_guard&) = delete;
        capture_guard& operator=(const capture_guard&) = delete;
        capture_guard(capture_guard&& other) noexcept : flag(std::exchange(other.flag, nullptr)) {}
        capture_guard& operator=(capture_guard&&) = delete;
        ~capture_guard() noexcept {
            if (flag != nullptr) {
                for (int i = 0; i < 50000; ++i) {
                    mthread::cpu_pause();
                }
                flag->store(true, std::memory_order_release);
            }
        }
    };

    std::atomic<bool> destroyed{false};
    {
        auto t = mthread::run([g = capture_guard{&destroyed}]() { (void)g.flag; });
        std::this_thread::sleep_for(5ms);
    }
    EXPECT(destroyed.load(std::memory_order_acquire));
}

TEST("worker_pool close cancels queued repeating tasks before they execute") {
    auto pool = mthread::workers(1).value();
    auto started = mthread::make_event();
    auto gate = mthread::make_event();

    auto blocker = pool.run([&] {
        started.set();
        (void)gate.wait();
    });
    REQUIRE(blocker.has_value());
    REQUIRE(started.wait().value_or(false));

    std::atomic<int> ran_count{0};
    auto repeating =
        pool.run_every(5ms, [&] { ran_count.fetch_add(1, std::memory_order_relaxed); });
    REQUIRE(repeating.has_value());

    auto closer = mthread::run([&] { return pool.close(); });
    while (pool.state() != mthread::pool_state::closing) {
        std::this_thread::sleep_for(1ms);
    }
    gate.set();

    EXPECT(closer.wait().has_value());
    EXPECT((pool.state() == mthread::pool_state::closed));
    EXPECT((repeating->state() == mthread::task_state::cancelled));
    EXPECT_EQ(ran_count.load(std::memory_order_relaxed), 0);
}

SUITE_END()
