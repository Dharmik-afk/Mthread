import std;
import mthread;

using namespace std::chrono_literals;

namespace {

struct job_item {
    explicit job_item(int job_id, std::unique_ptr<int> val) noexcept
        : id(job_id), payload(std::move(val)) {}

    int id;
    std::unique_ptr<int> payload;
};

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape) -- example uses std::println and std::make_shared
int main() {
    auto pool_res = mthread::workers(3);
    auto q_res = mthread::make_queue<job_item>(2);
    if (!pool_res || !q_res) {
        return 1;
    }
    const auto& pool = *pool_res;
    const auto& q = *q_res;

    mthread::stop_source stop_src;
    const mthread::stop_token tok = stop_src.token();
    std::atomic<int> total_sum{0};

    // Start 2 consumers draining jobs until the queue is closed and empty.
    auto make_consumer = [&]() {
        return pool.run([&q, &tok, &total_sum]() -> mthread::result<void> {
            for (;;) {
                auto item = q.get({.stop = tok});
                if (!item) {
                    if (item.error() == mthread::errc::closed) {
                        return mthread::ok();
                    }
                    return mthread::fail(item.error());
                }
                total_sum.fetch_add(*item->payload, std::memory_order_relaxed);
            }
        });
    };

    auto c1 = make_consumer();
    auto c2 = make_consumer();
    if (!c1 || !c2) {
        return 1;
    }

    // Producer submits 5 move-only, non-default-constructible jobs, then closes the queue.
    auto producer = pool.run([&q, &tok]() -> mthread::result<void> {
        for (int i = 1; i <= 5; ++i) {
            if (auto put_res = q.put(job_item{i, std::make_unique<int>(i * 10)}, {.stop = tok});
                !put_res) {
                return put_res;
            }
        }
        q.close();
        return mthread::ok();
    });
    if (!producer) {
        return 1;
    }

    if (!producer->wait() || !c1->wait() || !c2->wait()) {
        return 1;
    }
    if (total_sum.load(std::memory_order_relaxed) != 150) {
        return 1;
    }
    if (!pool.close()) {
        return 1;
    }

    std::println("[04] Processed 5 jobs via bounded queue (sum={})",
                 total_sum.load(std::memory_order_relaxed));
    return 0;
}
