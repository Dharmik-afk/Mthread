import std;
import mthread;

using namespace std::chrono_literals;

// NOLINTNEXTLINE(bugprone-exception-escape) -- example uses std::println and std::make_shared
int main() {
    auto pool_res = mthread::workers(2);
    if (!pool_res) {
        std::println(std::cerr, "Failed to create worker_pool: {}", pool_res.error().message());
        return 1;
    }
    const auto& pool = *pool_res;

    // 1. Immediate submission with priority.
    auto high_task = pool.run(mthread::priority::high, [] { return 10; });
    auto normal_task = pool.run([](int a, int b) { return a + b; }, 20, 12);
    if (!high_task || !normal_task || high_task->wait().value_or(0) != 10 ||
        normal_task->wait().value_or(0) != 32) {
        return 1;
    }

    // 2. Delayed and deadline scheduling (run_after / run_at).
    auto delayed = pool.run_after(15ms, [] { return 99; });
    auto scheduled = pool.run_at(mthread::clock::now() + 20ms, [] { return 101; });
    if (!delayed || !scheduled || delayed->wait().value_or(0) != 99 ||
        scheduled->wait().value_or(0) != 101) {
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
    if (!ticker) {
        return 1;
    }

    while (ticks.load(std::memory_order_relaxed) < 3) {
        std::this_thread::sleep_for(5ms);
    }
    ticker->stop();
    auto tick_end = ticker->wait();
    if (tick_end || tick_end.error() != mthread::errc::cancelled) {
        return 1;
    }
    std::println("[02] Repeating task stopped after {} ticks",
                 ticks.load(std::memory_order_relaxed));

    // 4. Calling close() from inside a worker thread fails with errc::misuse.
    auto bad_close = pool.run([&pool] { return pool.close(); });
    if (!bad_close) {
        return 1;
    }
    auto misuse_res = bad_close->wait();
    if (misuse_res || misuse_res.error() != mthread::errc::misuse) {
        return 1;
    }

    // 5. Graceful shutdown drains ready work and rejects subsequent submissions.
    if (!pool.close() || pool.state() != mthread::pool_state::closed) {
        return 1;
    }
    auto rejected = pool.run([] { return 1; });
    if (rejected || rejected.error() != mthread::errc::closed) {
        return 1;
    }
    std::println("[02] Worker pool closed cleanly (post-close error: {})",
                 rejected.error().message());
    return 0;
}
