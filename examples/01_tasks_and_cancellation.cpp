import std;
import mthread;

using namespace std::chrono_literals;

namespace {

mthread::result<int> fetch_and_double(const mthread::stop_token& stop, int input) {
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
    // 1. Standalone task with cooperative stop, deadline wait, and single-consume get().
    auto compute = mthread::spawn(fetch_and_double, 21);
    auto first = compute.get_in(500ms);
    if (!first || *first != 42 || compute.state() != mthread::task_state::completed) {
        std::println(std::cerr, "Unexpected task result");
        return 1;
    }
    if (auto again = compute.get(); again || again.error() != mthread::errc::misuse) {
        return 1;
    }
    std::println("[01] Standalone result: {}", *first);

    // 2. Move-only capture, move-only argument, and move-only return value.
    auto mv_task = mthread::spawn(
        [factor = std::make_unique<int>(3)](std::unique_ptr<int> payload) {
            return std::make_unique<int>((*payload) * (*factor));
        },
        std::make_unique<int>(14));
    auto mv_res = mv_task.get();
    if (!mv_res || **mv_res != 42) {
        return 1;
    }
    std::println("[01] Move-only result: {}", **mv_res);

    // 3. Explicit cancellation via stop_source + stop_hook callback and task::cancel().
    mthread::stop_source src;
    std::atomic<bool> hook_ran{false};
    auto hook = src.token().on_request(
        [&hook_ran]() noexcept { hook_ran.store(true, std::memory_order_release); });

    auto cancellable = mthread::spawn([](const mthread::stop_token& stop) -> mthread::result<void> {
        if (!stop.sleep(5s)) {
            return mthread::fail(mthread::errc::cancelled);
        }
        return mthread::ok();
    });

    (void)src.request_stop();
    cancellable.cancel();
    auto cancel_res = cancellable.get_in(500ms);
    if (cancel_res || cancel_res.error() != mthread::errc::cancelled ||
        !hook_ran.load(std::memory_order_acquire)) {
        return 1;
    }
    std::println("[01] Cancellation observed: {}", cancel_res.error());

    // 4. Cycle-free stop_source::link() propagation and weak-owner stop callback.
    mthread::stop_source parent;
    mthread::stop_source child;
    child.link(parent.token());
    auto owner = std::make_shared<std::atomic<bool>>(false);
    auto weak_hook = child.token().on_request_weak(
        std::weak_ptr<std::atomic<bool>>{owner},
        [](std::atomic<bool>& flag) noexcept { flag.store(true, std::memory_order_release); });
    (void)parent.request_stop();
    if (!child.stop_requested() || !owner->load(std::memory_order_acquire)) {
        return 1;
    }
    weak_hook.remove();
    std::println("[01] Linked stop and on_request_weak fired");
    return 0; // `hook` unregisters and waits for any in-flight callback automatically on exit.
}
