import std;
import mthread;

using namespace std::chrono_literals;

namespace {

mthread::result<int> fetch_and_double(const mthread::stop_token& stop, int input) {
    // Sleep cooperatively; wakes immediately if stop() is requested.
    if (!stop.sleep(15ms)) {
        return mthread::fail(mthread::errc::cancelled);
    }
    if (auto status = stop.check(); !status) {
        return mthread::fail(status.error());
    }
    return mthread::ok(input * 2);
}

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape) -- example uses std::println and std::make_shared
int main() {
    // 1. Standalone task with cooperative stop, timeout wait, and repeatable wait().
    auto compute = mthread::run(fetch_and_double, 21);
    auto first = compute.wait({.timeout = 500ms});
    auto second = compute.wait();
    if (!first || !second || *first != 42 || *second != 42 ||
        compute.state() != mthread::task_state::done) {
        std::println(std::cerr, "Unexpected task result");
        return 1;
    }
    std::println("[01] Standalone result: {}", *first);

    // 2. Move-only capture, move-only argument, and move-only return value.
    auto mv_task = mthread::run(
        [factor = std::make_unique<int>(3)](std::unique_ptr<int> payload) {
            return std::make_unique<int>((*payload) * (*factor));
        },
        std::make_unique<int>(14));
    auto mv_res = mv_task.wait();
    if (!mv_res || **mv_res != 42) {
        return 1;
    }
    // Second wait() on a move-only task returns errc::misuse instead of a null pointer.
    if (auto again = mv_task.wait(); again || again.error() != mthread::errc::misuse) {
        return 1;
    }
    std::println("[01] Move-only result: {}", **mv_res);

    // 3. Explicit cancellation via stop_source + stop_hook callback.
    mthread::stop_source src;
    std::atomic<bool> hook_ran{false};
    auto hook = src.token().on_request(
        [&hook_ran]() noexcept { hook_ran.store(true, std::memory_order_release); });

    auto cancellable = mthread::run([](const mthread::stop_token& stop) -> mthread::result<void> {
        if (!stop.sleep(5s)) {
            return mthread::fail(mthread::errc::cancelled);
        }
        return mthread::ok();
    });

    // Bridge external stop_source into task::stop() using a stop_hook, or stop directly.
    src.request_stop();
    cancellable.stop();
    auto cancel_res = cancellable.wait({.timeout = 500ms});
    if (cancel_res || cancel_res.error() != mthread::errc::cancelled ||
        !hook_ran.load(std::memory_order_acquire)) {
        return 1;
    }
    hook.remove();
    std::println("[01] Cancellation observed: {}", cancel_res.error().message());
    return 0;
}
