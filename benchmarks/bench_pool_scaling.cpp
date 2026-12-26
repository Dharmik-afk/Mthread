import std;
import mthread;

namespace {

void burn_work(std::uint64_t iters) noexcept {
    std::uint64_t acc = 0;
    for (std::uint64_t k = 0; k < iters; ++k) {
        acc = (acc * 6364136223846793005ULL) + k;
    }
    if (acc == 42) {
        mthread::cpu_pause();
    }
}

void report(std::string_view label, std::size_t threads, std::size_t total_tasks,
            std::int64_t elapsed_us) {
    const double tps =
        elapsed_us > 0 ? (static_cast<double>(total_tasks) * 1e6) / static_cast<double>(elapsed_us)
                       : 0.0;
    std::println("  [{}] threads={}: {} us ({:.0f} tasks/s)", label, threads, elapsed_us, tps);
}

int run_external_burst(std::size_t threads, std::size_t total_tasks) {
    auto pool_res = mthread::worker_pool::create(threads);
    if (!pool_res) {
        return 1;
    }
    auto pool = std::move(*pool_res);
    mthread::latch done{static_cast<std::ptrdiff_t>(total_tasks)};
    mthread::stopwatch sw;
    for (std::size_t i = 0; i < total_tasks; ++i) {
        if (!pool.post([&done] {
                burn_work(64);
                done.count_down();
            })) {
            return 1;
        }
    }
    if (!done.await()) {
        return 1;
    }
    report("external", threads, total_tasks, sw.elapsed<std::chrono::microseconds>().count());
    return 0;
}

int run_nested_stealing(std::size_t threads, std::size_t parents, std::size_t children) {
    auto pool_res = mthread::worker_pool::create(threads);
    if (!pool_res) {
        return 1;
    }
    auto pool = std::move(*pool_res);
    const std::size_t total_tasks = parents * children;
    mthread::latch done{static_cast<std::ptrdiff_t>(total_tasks)};
    mthread::stopwatch sw;
    auto spawn = [&pool, &done, children] {
        for (std::size_t c = 0; c < children; ++c) {
            if (!pool.post([&done] {
                    burn_work(64);
                    done.count_down();
                })) {
                std::abort();
            }
        }
    };
    for (std::size_t p = 0; p < parents; ++p) {
        if (!pool.post(spawn)) {
            return 1;
        }
    }
    if (!done.await()) {
        return 1;
    }
    report("nested  ", threads, total_tasks, sw.elapsed<std::chrono::microseconds>().count());
    return 0;
}

int run_compute_bound(std::size_t threads, std::size_t total_tasks) {
    auto pool_res = mthread::worker_pool::create(threads);
    if (!pool_res) {
        return 1;
    }
    auto pool = std::move(*pool_res);
    mthread::latch done{static_cast<std::ptrdiff_t>(total_tasks)};
    mthread::stopwatch sw;
    for (std::size_t i = 0; i < total_tasks; ++i) {
        if (!pool.post([&done] {
                burn_work(12000);
                done.count_down();
            })) {
            return 1;
        }
    }
    if (!done.await()) {
        return 1;
    }
    report("compute ", threads, total_tasks, sw.elapsed<std::chrono::microseconds>().count());
    return 0;
}

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape) -- benchmark prints results via std::println
int main() {
    const std::size_t hw = std::max<std::size_t>(1, std::thread::hardware_concurrency());
    const std::size_t max_threads = std::min<std::size_t>(8, std::max<std::size_t>(2, hw));

    std::println("bench_pool_scaling (hw={})", hw);
    for (std::size_t threads = 1; threads <= max_threads; threads *= 2) {
        if (run_external_burst(threads, 20000) != 0) {
            return 1;
        }
        if (run_nested_stealing(threads, 8, 2500) != 0) {
            return 1;
        }
        if (run_compute_bound(threads, 4000) != 0) {
            return 1;
        }
    }
    return 0;
}
