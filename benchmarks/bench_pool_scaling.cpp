import std;
import mthread;

// NOLINTNEXTLINE(bugprone-exception-escape) -- benchmark prints results via std::println
int main() {
    constexpr std::size_t total_tasks = 20000;
    const std::size_t hw = std::max<std::size_t>(1, std::thread::hardware_concurrency());
    const std::size_t max_threads = std::min<std::size_t>(8, std::max<std::size_t>(2, hw));

    std::println("bench_pool_scaling ({} tasks, hw={})", total_tasks, hw);
    for (std::size_t threads = 1; threads <= max_threads; threads *= 2) {
        auto pool_res = mthread::worker_pool::create(threads);
        if (!pool_res) {
            std::println(std::cerr, "failed to create pool with {} threads: {}", threads,
                         pool_res.error());
            return 1;
        }
        auto pool = std::move(*pool_res);
        mthread::latch done{static_cast<std::ptrdiff_t>(total_tasks)};
        mthread::stopwatch sw;

        for (std::size_t i = 0; i < total_tasks; ++i) {
            auto posted = pool.post([&done] {
                std::uint64_t acc = 0;
                for (std::uint64_t k = 0; k < 64; ++k) {
                    acc = (acc * 6364136223846793005ULL) + k;
                }
                if (acc == 42) {
                    mthread::cpu_pause();
                }
                done.count_down();
            });
            if (!posted) {
                std::println(std::cerr, "post failed: {}", posted.error());
                return 1;
            }
        }

        if (auto waited = done.await(); !waited) {
            std::println(std::cerr, "latch await failed: {}", waited.error());
            return 1;
        }
        const auto elapsed_us = sw.elapsed<std::chrono::microseconds>().count();
        const double tasks_per_sec =
            elapsed_us > 0 ? (static_cast<double>(total_tasks) * 1e6) /
                                 static_cast<double>(elapsed_us)
                           : 0.0;
        std::println("  threads={}: {} us ({:.0f} tasks/s)", threads, elapsed_us, tasks_per_sec);
    }
    return 0;
}
