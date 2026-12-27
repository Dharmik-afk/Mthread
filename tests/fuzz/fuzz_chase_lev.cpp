#include "chase_lev.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <thread>
#include <vector>

namespace {

void fuzz_single_thread_oracle(const std::uint8_t* data, std::size_t size) {
    // Exercise dynamic ring_buffer growth starting below default (min internal cap is 16).
    const std::size_t init_cap = 16U + (static_cast<std::size_t>(data[0] & 0x03U) * 16U);
    mthread::exec::chase_lev_deque<int> dq(init_cap);
    std::vector<int> oracle;
    oracle.reserve(128);

    int next_id = 1;
    const std::size_t ops = size < 192 ? size : 192;
    for (std::size_t i = 0; i < ops; ++i) {
        const std::uint8_t op = data[i] & 0x03U;
        if (op <= 1U && next_id <= 160) {
            if (!dq.push(next_id)) {
                std::abort();
            }
            oracle.push_back(next_id);
            ++next_id;
        } else if (op == 2U) {
            int val = 0;
            const bool got = dq.pop(val);
            if (oracle.empty()) {
                if (got) {
                    std::abort();
                }
            } else {
                if (!got || val != oracle.back()) {
                    std::abort();
                }
                oracle.pop_back();
            }
        } else {
            int val = 0;
            const auto res = dq.steal(val);
            if (oracle.empty()) {
                if (res != mthread::exec::steal_result::empty) {
                    std::abort();
                }
            } else {
                if (res != mthread::exec::steal_result::value || val != oracle.front()) {
                    std::abort();
                }
                oracle.erase(oracle.begin());
            }
        }
    }

    int val = 0;
    while (dq.pop(val)) {
        if (oracle.empty() || val != oracle.back()) {
            std::abort();
        }
        oracle.pop_back();
    }
    if (!oracle.empty()) {
        std::abort();
    }
}

void fuzz_concurrent_conservation(const std::uint8_t* data, std::size_t size) {
    const int num_items = 8 + static_cast<int>(data[0] & 0x3FU); // 8..71 (forces growth)
    const int num_thieves = 1 + static_cast<int>(data[1] & 0x01U);
    mthread::exec::chase_lev_deque<int> dq(16);

    std::vector<std::atomic<int>> seen(static_cast<std::size_t>(num_items) + 1U);
    std::atomic<int> total_taken{0};
    std::atomic<bool> owner_done{false};

    auto record = [&](int item) noexcept {
        if (item < 1 || item > num_items) {
            std::abort();
        }
        const int prev =
            seen[static_cast<std::size_t>(item)].fetch_add(1, std::memory_order_relaxed);
        if (prev != 0) {
            std::abort();
        }
        total_taken.fetch_add(1, std::memory_order_relaxed);
    };

    std::vector<std::thread> thieves;
    thieves.reserve(static_cast<std::size_t>(num_thieves));
    for (int tid = 0; tid < num_thieves; ++tid) {
        thieves.emplace_back([&, tid] {
            int empty_streak = 0;
            for (int iter = 0; iter < num_items * 8; ++iter) {
                int val = 0;
                const auto res = dq.steal(val);
                if (res == mthread::exec::steal_result::value) {
                    empty_streak = 0;
                    record(val);
                } else if (res == mthread::exec::steal_result::empty) {
                    if (owner_done.load(std::memory_order_acquire)) {
                        ++empty_streak;
                        if (empty_streak > 4) {
                            break;
                        }
                    } else if (((iter + tid) & 0x07) == 0) {
                        std::this_thread::yield();
                    }
                }
            }
        });
    }

    for (int id = 1; id <= num_items; ++id) {
        if (!dq.push(id)) {
            std::abort();
        }
        const std::uint8_t byte = data[static_cast<std::size_t>(id) % size];
        if ((byte & 0x03U) == 0U) {
            int val = 0;
            if (dq.pop(val)) {
                record(val);
            }
        }
    }

    int val = 0;
    while (dq.pop(val)) {
        record(val);
    }
    owner_done.store(true, std::memory_order_release);

    for (auto& t : thieves) {
        t.join();
    }
    while (dq.pop(val)) {
        record(val);
    }

    if (total_taken.load(std::memory_order_relaxed) != num_items) {
        std::abort();
    }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size < 2U) {
        return 0;
    }
    fuzz_single_thread_oracle(data, size);
    if ((data[0] & 0x07U) == 0U) {
        fuzz_concurrent_conservation(data, size);
    }
    return 0;
}
