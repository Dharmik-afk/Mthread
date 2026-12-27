import std;
import mthread;

namespace {

using namespace std::chrono_literals;

void fuzz_single_thread_oracle(const std::uint8_t* data, std::size_t size) {
    const std::size_t cap = 1U + static_cast<std::size_t>(data[0] & 0x0FU); // 1..16
    auto q_res = mthread::queue<std::uint32_t>::create(cap);
    if (!q_res) {
        std::abort();
    }
    auto q = std::move(*q_res);
    std::deque<std::uint32_t> oracle;
    bool closed = false;
    std::uint32_t next_val = 1;

    mthread::stop_source ss;
    const auto tok = ss.token();

    const std::size_t ops = size < 192 ? size : 192;
    for (std::size_t i = 1; i < ops; ++i) {
        const std::uint8_t op = data[i] % 6U;
        if (q.capacity() != cap || q.size() != oracle.size() || q.closed() != closed) {
            std::abort();
        }
        switch (op) {
        case 0:
        case 1: {
            const auto res = q.put_in(0ms, next_val);
            if (closed) {
                if (res || res.error() != mthread::errc::closed) {
                    std::abort();
                }
            } else if (oracle.size() == cap) {
                if (res || res.error() != mthread::errc::timed_out) {
                    std::abort();
                }
            } else {
                if (!res) {
                    std::abort();
                }
                oracle.push_back(next_val++);
            }
            break;
        }
        case 2:
        case 3: {
            const auto res = q.get_in(0ms);
            if (oracle.empty()) {
                const auto expected = closed ? mthread::errc::closed : mthread::errc::timed_out;
                if (res || res.error() != expected) {
                    std::abort();
                }
            } else {
                if (!res || *res != oracle.front()) {
                    std::abort();
                }
                oracle.pop_front();
            }
            break;
        }
        case 4: {
            // Exercise cancellation-beats-timeout ordering on full/empty wait.
            if (!ss.stop_requested()) {
                (void)ss.request_stop();
            }
            if (oracle.empty() && !closed) {
                const auto res = q.get_in(0ms, tok);
                if (res || res.error() != mthread::errc::cancelled) {
                    std::abort();
                }
            } else if (oracle.size() == cap && !closed) {
                const auto res = q.put_in(0ms, next_val, tok);
                if (res || res.error() != mthread::errc::cancelled) {
                    std::abort();
                }
            }
            break;
        }
        default: {
            if (!closed && (data[i] & 0xF0U) == 0xF0U) {
                q.close();
                closed = true;
            }
            break;
        }
        }
    }

    q.close();
    while (!oracle.empty()) {
        const auto res = q.get_in(0ms);
        if (!res || *res != oracle.front()) {
            std::abort();
        }
        oracle.pop_front();
    }
    const auto tail = q.get_in(0ms);
    if (tail || tail.error() != mthread::errc::closed) {
        std::abort();
    }
}

void fuzz_concurrent_schedule(const std::uint8_t* data, std::size_t size) {
    const std::size_t cap = 1U + static_cast<std::size_t>(data[0] & 0x07U); // 1..8
    const std::uint32_t per_prod = 4U + static_cast<std::uint32_t>(data[1] & 0x0FU);
    const std::uint32_t total = per_prod * 2U;
    const bool early_close = (size > 2U) && ((data[2] & 0x03U) == 0U);
    const bool early_stop = (size > 2U) && ((data[2] & 0x0CU) == 0x04U);

    auto q_res = mthread::queue<std::uint32_t>::create(cap);
    if (!q_res) {
        std::abort();
    }
    auto q = std::move(*q_res);
    mthread::stop_source ss;
    const auto tok = ss.token();

    std::vector<std::atomic<int>> seen(static_cast<std::size_t>(total) + 1U);
    std::atomic<std::uint32_t> produced{0};
    std::atomic<std::uint32_t> consumed{0};
    std::atomic<int> producers_done{0};

    auto producer = [&](std::uint32_t base) {
        for (std::uint32_t i = 1; i <= per_prod; ++i) {
            const std::uint32_t val = base + i;
            while (true) {
                const auto res = q.put_in(50ms, val, tok);
                if (res) {
                    produced.fetch_add(1, std::memory_order_relaxed);
                    break;
                }
                if (res.error() == mthread::errc::timed_out) {
                    continue;
                }
                if (producers_done.fetch_add(1, std::memory_order_acq_rel) == 1) {
                    q.close();
                }
                return;
            }
        }
        if (producers_done.fetch_add(1, std::memory_order_acq_rel) == 1) {
            q.close();
        }
    };

    auto consumer = [&]() {
        while (true) {
            const auto res = q.get_in(50ms, tok);
            if (!res) {
                if (res.error() == mthread::errc::closed ||
                    res.error() == mthread::errc::cancelled) {
                    break;
                }
                continue;
            }
            if (*res < 1U || *res > total) {
                std::abort();
            }
            if (seen[static_cast<std::size_t>(*res)].fetch_add(1, std::memory_order_relaxed) != 0) {
                std::abort();
            }
            consumed.fetch_add(1, std::memory_order_relaxed);
        }
    };

    std::thread p1(producer, 0U);
    std::thread p2(producer, per_prod);
    std::thread c1(consumer);
    std::thread c2(consumer);

    if (early_stop) {
        (void)ss.request_stop();
    } else if (early_close) {
        q.close();
    }

    p1.join();
    p2.join();
    c1.join();
    c2.join();

    if (!early_stop && !early_close) {
        if (produced.load(std::memory_order_relaxed) != total ||
            consumed.load(std::memory_order_relaxed) != total) {
            std::abort();
        }
    } else if (consumed.load(std::memory_order_relaxed) >
               produced.load(std::memory_order_relaxed)) {
        std::abort();
    }
}

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape) -- fuzz harness aborts on invariant violations
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size < 2U) {
        return 0;
    }
    fuzz_single_thread_oracle(data, size);
    if ((data[0] & 0x07U) == 0U) {
        fuzz_concurrent_schedule(data, size);
    }
    return 0;
}
