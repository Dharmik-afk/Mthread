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
    auto q_res = mthread::queue<job_item>::create(2);
    if (!q_res) {
        return 1;
    }
    auto q = std::move(*q_res);
    mthread::guarded<int> total_sum{0};
    mthread::deadline budget = 2s;

    // Producer and consumers block on each other, so mthread::thread_scope runs each on a
    // dedicated thread.
    auto piped = mthread::thread_scope([&](mthread::task_scope& s) {
        for (int w = 0; w < 2; ++w) {
            s.run([&q, &total_sum, budget, tok = s.token()]() -> mthread::result<void> {
                for (;;) {
                    auto item = q.get_in(budget, tok);
                    if (!item) {
                        if (item.error() == mthread::errc::closed) {
                            return mthread::ok();
                        }
                        return mthread::fail(item.error());
                    }
                    total_sum.with([&](int& sum) { sum += *item->payload; });
                }
            });
        }

        s.run([&q, budget, tok = s.token()]() -> mthread::result<void> {
            for (int i = 1; i <= 5; ++i) {
                if (auto put_res =
                        q.put_in(budget, job_item{i, std::make_unique<int>(i * 10)}, tok);
                    !put_res) {
                    q.close();
                    return put_res;
                }
            }
            q.close();
            return mthread::ok();
        });
    });

    if (!piped) {
        std::println(std::cerr, "[04] Pipeline failed: {}", piped.error());
        return 1;
    }
    const int sum = total_sum.load();
    if (sum != 150) {
        return 1;
    }

    std::println("[04] Processed 5 jobs via bounded queue + scope (sum={})", sum);
    return 0;
}
