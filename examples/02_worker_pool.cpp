import std;
import mthread;

using namespace std::chrono_literals;

// NOLINTNEXTLINE(bugprone-exception-escape) -- example uses std::println and std::make_shared
int main() {
    auto pool_res = mthread::worker_pool::create(2);
    if (!pool_res) {
        std::println(std::cerr, "Failed to create worker_pool: {}", pool_res.error());
        return 1;
    }
    auto pool = std::move(*pool_res);

    // 1. Immediate submission with priority + fire-and-forget post().
    auto high_task = pool.run(mthread::priority::high, [] { return 10; });
    auto normal_task = pool.run([](int a, int b) { return a + b; }, 20, 12);
    if (high_task.get().value_or(0) != 10 || normal_task.get().value_or(0) != 32) {
        return 1;
    }
    if (!pool.post([] {})) {
        return 1;
    }

    // 2. Delayed and deadline scheduling (run_after / run_at).
    auto delayed = pool.run_after(15ms, [] { return 99; });
    auto scheduled = pool.run_at(mthread::clock::now() + 20ms, [] { return 101; });
    if (delayed.get().value_or(0) != 99 || scheduled.get().value_or(0) != 101) {
        return 1;
    }

    // 3. Periodic repeating work (run_every) stopped cleanly by the caller.
    std::atomic<int> ticks{0};
    auto ticker =
        pool.run_every(8ms, [&ticks](const mthread::stop_token& stop) -> mthread::result<void> {
            if (auto check = stop.check(); !check) {
                return check;
            }
            ticks.fetch_add(1, std::memory_order_relaxed);
            return mthread::ok();
        });

    while (ticks.load(std::memory_order_relaxed) < 3) {
        std::this_thread::sleep_for(5ms);
    }
    ticker.cancel();
    auto tick_end = ticker.get();
    if (tick_end || tick_end.error() != mthread::errc::cancelled) {
        return 1;
    }
    std::println("[02] Repeating task stopped after {} ticks",
                 ticks.load(std::memory_order_relaxed));

    // 4. Worker detection (in_worker()), pool scope(), and close() misuse guard.
    auto bad_close = pool.run([&pool]() -> mthread::result<void> {
        if (!pool.in_worker()) {
            return mthread::fail(mthread::errc::misuse);
        }
        return pool.close();
    });
    auto misuse_res = bad_close.get();
    if (misuse_res || misuse_res.error() != mthread::errc::misuse) {
        return 1;
    }

    std::atomic<int> scoped_sum{0};
    if (auto sr = pool.scope([&scoped_sum](mthread::task_scope& s) {
            s.run([&scoped_sum] { scoped_sum.fetch_add(20, std::memory_order_relaxed); });
            s.run([&scoped_sum] { scoped_sum.fetch_add(22, std::memory_order_relaxed); });
        });
        !sr || scoped_sum.load(std::memory_order_relaxed) != 42) {
        return 1;
    }

    // 5. Graceful shutdown drains ready work; subsequent submissions yield closed tasks.
    if (auto close_res = pool.close(); !close_res || pool.state() != mthread::pool_state::closed) {
        return 1;
    }
    auto rejected = pool.run([] { return 1; });
    auto rejected_res = rejected.get();
    if (rejected_res || rejected_res.error() != mthread::errc::closed) {
        return 1;
    }

    // 6. Immediate shutdown via stop() (cancels and joins; no trailing close() needed).
    auto cancel_pool = mthread::worker_pool::create(1).value();
    auto sleeper = cancel_pool.run([](const mthread::stop_token& tok) {
        return tok.sleep(5s) ? mthread::ok() : mthread::fail(mthread::errc::cancelled);
    });
    if (auto stop_res = cancel_pool.stop(); !stop_res) {
        return 1;
    }
    const auto sleep_res = sleeper.get();
    if (sleep_res || sleep_res.error() != mthread::errc::cancelled) {
        return 1;
    }
    std::println("[02] Worker pool closed cleanly (post-close: {}, stop: {})", rejected_res.error(),
                 sleep_res.error());
    return 0;
}
