import std;
import mthread;

namespace {

using namespace std::chrono_literals;

[[nodiscard]] std::int64_t percentile(const std::vector<std::int64_t>& sorted, double p) noexcept {
    if (sorted.empty()) {
        return 0;
    }
    const double scaled = p * static_cast<double>(sorted.size() - 1U);
    const auto idx = static_cast<std::size_t>(std::llround(scaled));
    return sorted[std::min(idx, sorted.size() - 1U)];
}

void print_latency(std::string_view label, std::vector<std::int64_t>& samples_ns,
                   std::int64_t throughput_ops = 0, std::int64_t elapsed_ns = 0) {
    std::ranges::sort(samples_ns);
    const double p50_us = static_cast<double>(percentile(samples_ns, 0.50)) / 1e3;
    const double p95_us = static_cast<double>(percentile(samples_ns, 0.95)) / 1e3;
    const double p99_us = static_cast<double>(percentile(samples_ns, 0.99)) / 1e3;
    const double p999_us = static_cast<double>(percentile(samples_ns, 0.999)) / 1e3;
    const double max_us = samples_ns.empty() ? 0.0 : static_cast<double>(samples_ns.back()) / 1e3;

    if (throughput_ops > 0 && elapsed_ns > 0) {
        const double ops_s =
            (static_cast<double>(throughput_ops) * 1e9) / static_cast<double>(elapsed_ns);
        std::println("  [{}] n={} {:.0f} ops/s | p50={:.1f}us p95={:.1f}us p99={:.1f}us "
                     "p99.9={:.1f}us max={:.1f}us",
                     label, samples_ns.size(), ops_s, p50_us, p95_us, p99_us, p999_us, max_us);
    } else {
        std::println("  [{}] n={} | p50={:.1f}us p95={:.1f}us p99={:.1f}us "
                     "p99.9={:.1f}us max={:.1f}us",
                     label, samples_ns.size(), p50_us, p95_us, p99_us, p999_us, max_us);
    }
}

void burn_work(std::uint64_t iters) noexcept {
    std::uint64_t acc = 0;
    for (std::uint64_t k = 0; k < iters; ++k) {
        acc = (acc * 6364136223846793005ULL) + k;
    }
    if (acc == 42) {
        mthread::cpu_pause();
    }
}

int bench_pool_wakeup_latency(std::size_t threads, std::size_t warmup, std::size_t samples,
                              bool idle_park) {
    auto pool_res = mthread::worker_pool::create(threads);
    if (!pool_res) {
        return 1;
    }
    auto pool = std::move(*pool_res);
    std::vector<std::int64_t> lat_ns;
    lat_ns.reserve(samples);

    for (std::size_t i = 0; i < warmup + samples; ++i) {
        if (idle_park) {
            std::this_thread::sleep_for(250us);
        }
        mthread::latch done{1};
        mthread::time_point started{};
        const auto posted_at = mthread::clock::now();
        if (!pool.post([&done, &started] {
                started = mthread::clock::now();
                done.count_down();
            })) {
            return 1;
        }
        if (!done.await()) {
            return 1;
        }
        if (i >= warmup) {
            const auto ns =
                std::chrono::duration_cast<std::chrono::nanoseconds>(started - posted_at).count();
            lat_ns.push_back(std::max<std::int64_t>(0, ns));
        }
    }

    const auto label = idle_park ? "wakeup pool-parked" : "wakeup pool-warm  ";
    print_latency(label, lat_ns);
    return pool.close() ? 0 : 1;
}

int bench_event_wakeup_latency(std::size_t warmup, std::size_t samples) {
    std::vector<std::int64_t> lat_ns;
    lat_ns.reserve(samples);

    mthread::event go;
    mthread::event ready;
    std::atomic<bool> stop{false};
    std::atomic<std::int64_t> woke_ns{0};

    std::thread waiter([&] {
        while (true) {
            ready.set();
            if (!go.await()) {
                return;
            }
            if (stop.load(std::memory_order_acquire)) {
                return;
            }
            woke_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(
                              mthread::clock::now().time_since_epoch())
                              .count(),
                          std::memory_order_release);
            go.reset();
        }
    });

    for (std::size_t i = 0; i < warmup + samples; ++i) {
        if (!ready.await()) {
            return 1;
        }
        ready.reset();
        std::this_thread::sleep_for(100us);
        const auto sent_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                 mthread::clock::now().time_since_epoch())
                                 .count();
        go.set();
        while (woke_ns.load(std::memory_order_acquire) < sent_ns) {
            mthread::cpu_pause();
        }
        if (i >= warmup) {
            lat_ns.push_back(woke_ns.load(std::memory_order_acquire) - sent_ns);
        }
    }

    stop.store(true, std::memory_order_release);
    go.set();
    waiter.join();

    print_latency("wakeup event      ", lat_ns);
    return 0;
}

int bench_oversubscription(std::size_t threads, std::size_t total_tasks) {
    auto pool_res = mthread::worker_pool::create(threads);
    if (!pool_res) {
        return 1;
    }
    auto pool = std::move(*pool_res);
    std::vector<std::int64_t> sched_ns(total_tasks, 0);
    mthread::latch done{static_cast<std::ptrdiff_t>(total_tasks)};

    const auto start = mthread::clock::now();
    for (std::size_t i = 0; i < total_tasks; ++i) {
        const auto enqueued = mthread::clock::now();
        if (!pool.post([&done, &sched_ns, i, enqueued] {
                const auto started = mthread::clock::now();
                sched_ns[i] =
                    std::chrono::duration_cast<std::chrono::nanoseconds>(started - enqueued)
                        .count();
                burn_work(256);
                done.count_down();
            })) {
            return 1;
        }
    }
    if (!done.await()) {
        return 1;
    }
    const auto elapsed_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(mthread::clock::now() - start).count();

    const std::string label = std::format("oversub t={:<2}", threads);
    print_latency(label, sched_ns, static_cast<std::int64_t>(total_tasks), elapsed_ns);
    return pool.close() ? 0 : 1;
}

int bench_mixed_queue_contention(std::size_t pairs, std::size_t capacity,
                                 std::size_t items_per_producer) {
    auto q_res = mthread::queue<std::uint64_t>::create(capacity);
    if (!q_res) {
        return 1;
    }
    auto q = std::move(*q_res);
    const std::size_t total_items = pairs * items_per_producer;

    std::vector<std::vector<std::int64_t>> put_samples(pairs);
    std::vector<std::vector<std::int64_t>> get_samples(pairs);
    for (std::size_t i = 0; i < pairs; ++i) {
        put_samples[i].reserve(items_per_producer);
        get_samples[i].reserve(items_per_producer);
    }

    mthread::latch start_gate{static_cast<std::ptrdiff_t>(pairs * 2U)};
    std::atomic<std::size_t> producers_left{pairs};
    std::atomic<std::size_t> consumed{0};

    std::vector<std::thread> workers;
    workers.reserve(pairs * 2U);

    const auto t0 = mthread::clock::now();
    for (std::size_t p = 0; p < pairs; ++p) {
        workers.emplace_back([&, p] {
            start_gate.count_down();
            (void)start_gate.await();
            for (std::size_t k = 0; k < items_per_producer; ++k) {
                const auto op0 = mthread::clock::now();
                if (!q.put(static_cast<std::uint64_t>((p * items_per_producer) + k))) {
                    std::abort();
                }
                put_samples[p].push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                             mthread::clock::now() - op0)
                                             .count());
            }
            if (producers_left.fetch_sub(1U, std::memory_order_acq_rel) == 1U) {
                q.close();
            }
        });

        workers.emplace_back([&, p] {
            start_gate.count_down();
            (void)start_gate.await();
            while (true) {
                const auto op0 = mthread::clock::now();
                const auto res = q.get();
                if (!res) {
                    if (res.error() == mthread::errc::closed) {
                        break;
                    }
                    std::abort();
                }
                get_samples[p].push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                             mthread::clock::now() - op0)
                                             .count());
                consumed.fetch_add(1U, std::memory_order_relaxed);
            }
        });
    }

    for (auto& w : workers) {
        w.join();
    }
    const auto elapsed_ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(mthread::clock::now() - t0).count();

    if (consumed.load(std::memory_order_relaxed) != total_items) {
        return 1;
    }

    std::vector<std::int64_t> all_puts;
    std::vector<std::int64_t> all_gets;
    all_puts.reserve(total_items);
    all_gets.reserve(total_items);
    for (std::size_t i = 0; i < pairs; ++i) {
        all_puts.insert(all_puts.end(), put_samples[i].begin(), put_samples[i].end());
        all_gets.insert(all_gets.end(), get_samples[i].begin(), get_samples[i].end());
    }

    print_latency(std::format("queue {}P/{}C cap={:<4} put", pairs, pairs, capacity), all_puts,
                  static_cast<std::int64_t>(total_items), elapsed_ns);
    print_latency(std::format("queue {}P/{}C cap={:<4} get", pairs, pairs, capacity), all_gets,
                  static_cast<std::int64_t>(total_items), elapsed_ns);
    return 0;
}

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape) -- benchmark prints results via std::println
int main(int argc, char** argv) {
    bool quick = false;
    const std::span<char*> args{argv, static_cast<std::size_t>(std::max(0, argc))};
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (std::string_view{args[i]} == "--quick") {
            quick = true;
        }
    }

    const std::size_t hw = std::max<std::size_t>(1U, std::thread::hardware_concurrency());
    const std::size_t wakeup_warmup = quick ? 32U : 128U;
    const std::size_t wakeup_warm_samples = quick ? 500U : 4000U;
    const std::size_t wakeup_park_samples = quick ? 100U : 1000U;
    const std::size_t oversub_tasks = quick ? 1000U : 8000U;
    const std::size_t queue_items_per_prod = quick ? 500U : 5000U;

    std::println("bench_latency_contention (hw={}, mode={})", hw, quick ? "quick" : "full");

    std::println("\nWakeup tail latency:");
    if (bench_pool_wakeup_latency(std::min<std::size_t>(hw, 4U), wakeup_warmup, wakeup_warm_samples,
                                  false) != 0) {
        return 1;
    }
    if (bench_pool_wakeup_latency(std::min<std::size_t>(hw, 4U), wakeup_warmup / 2U,
                                  wakeup_park_samples, true) != 0) {
        return 1;
    }
    if (bench_event_wakeup_latency(wakeup_warmup / 2U, wakeup_park_samples) != 0) {
        return 1;
    }

    std::println("\nOversubscription behavior:");
    const std::array<std::size_t, 4> counts{
        1U,
        std::min<std::size_t>(hw, 32U),
        std::min<std::size_t>(hw * 2U, 32U),
        std::min<std::size_t>(hw * 4U, 32U),
    };
    std::size_t prev = 0;
    for (const std::size_t t : counts) {
        if (t == prev) {
            continue;
        }
        prev = t;
        if (bench_oversubscription(t, oversub_tasks) != 0) {
            return 1;
        }
    }

    std::println("\nMixed producer-consumer queue contention:");
    for (const std::size_t cap : {std::size_t{64}, std::size_t{4096}}) {
        for (const std::size_t pairs : {std::size_t{1}, std::size_t{2}, std::size_t{4}}) {
            if (bench_mixed_queue_contention(pairs, cap, queue_items_per_prod) != 0) {
                return 1;
            }
        }
    }
    return 0;
}
