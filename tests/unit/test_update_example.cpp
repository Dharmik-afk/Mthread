import std;
import mthread;

using namespace std::chrono_literals;

enum class parse_err : std::uint8_t { empty, invalid };

// Compiles and runs plan/archive/v0.1.1-api-update.md Section 5 example
// (updated for v0.2.0 deadline-first queue::put_in and v0.3.0-alpha.1 spawn/thread_scope).
// NOLINTNEXTLINE(bugprone-exception-escape)
int main() {
    mthread::stopwatch timer;
    mthread::deadline budget = 1s;
    mthread::guarded<int> total{0};
    mthread::queue<int> jobs(16);

    auto piped = mthread::thread_scope([&](mthread::task_scope& s) {
        s.run([&]() -> mthread::result<void> {
            for (int i = 1; i <= 10; ++i) {
                if (auto sent = jobs.put_in(budget, i); !sent) {
                    jobs.close();
                    return std::unexpected(sent.error());
                }
            }
            jobs.close();
            return {};
        });

        for (int w = 0; w < 2; ++w) {
            s.run([&]() -> mthread::result<void> {
                while (true) {
                    auto item = jobs.get_in(budget);
                    if (!item) {
                        if (item.error() == mthread::errc::closed) {
                            return {};
                        }
                        return std::unexpected(item.error());
                    }
                    total.with([&](int& sum) { sum += *item; });
                }
            });
        }
    });

    if (!piped) {
        std::println(std::cerr, "pipeline failed: {}", piped.error());
        return 1;
    }

    auto parse = mthread::spawn(
        // Preserves plan/archive/v0.1.1-api-update.md Section 5 text.
        // NOLINTNEXTLINE(performance-unnecessary-value-param)
        [](mthread::stop_token, std::string_view text) -> std::expected<int, parse_err> {
            if (text.empty()) {
                return std::unexpected(parse_err::empty);
            }
            int value = 0;
            auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
            if (ec != std::errc{} || end != text.data() + text.size()) {
                return std::unexpected(parse_err::invalid);
            }
            return value;
        },
        "42");

    auto outcome = parse.get_in(budget);
    if (!outcome) {
        std::println(std::cerr, "execution failed: {}", outcome.error());
        return 1;
    }
    if (!*outcome) {
        std::println(std::cerr, "parse failed: {}", std::to_underlying(outcome->error()));
        return 1;
    }
    if (**outcome != 42 || total.load() != 55) {
        return 1;
    }

    std::println("Parsed: {}, Sum: {}, Elapsed: {}", **outcome, total.load(),
                 timer.elapsed<std::chrono::milliseconds>());

    // Pool-based fan-out snippet from plan/archive/v0.1.1-api-update.md Section 5.
    mthread::worker_pool pool;

    auto doubled = pool.run(mthread::priority::high, [](int x) { return x * 2; }, 21);
    auto status = pool.post([] {});
    // Preserves plan/archive/v0.1.1-api-update.md Section 5 text.
    // NOLINTNEXTLINE(performance-unnecessary-value-param)
    auto tick = pool.run_every(250ms, [](mthread::stop_token) {});

    if (!status) {
        return 1;
    }
    if (auto v = doubled.get_in(500ms)) {
        if (*v != 42) {
            return 1;
        }
        std::println("{}", *v);
    } else {
        return 1;
    }
    tick.cancel();
    return 0;
}
