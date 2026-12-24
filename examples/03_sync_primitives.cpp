import std;
import mthread;

using namespace std::chrono_literals;

// NOLINTNEXTLINE(bugprone-exception-escape) -- example uses std::println and std::make_shared
int main() {
    // 1. Lock & guarded<T>: RAII mutual exclusion, try_hold, and guarded state access.
    {
        mthread::lock lk;
        auto guard = lk.hold();
        mthread::stop_source unused;
        if (auto second = lk.hold(unused.token());
            second || second.error() != mthread::errc::misuse) {
            return 1;
        }
        if (lk.try_hold().has_value()) {
            return 1;
        }
        guard.release();

        mthread::guarded<int> counter{40};
        const int result = counter.with([](int& v) {
            v += 2;
            return v;
        });
        if (result != 42) {
            return 1;
        }
        std::println("[03] Lock and guarded<T> checks passed (counter={})", counter.load());
    }

    // 2. Limit: bounded concurrency slots (counting semaphore).
    {
        auto lim_res = mthread::limit::create(2);
        if (!lim_res) {
            return 1;
        }
        auto lim = std::move(*lim_res);

        auto slot1 = lim.hold();
        auto slot2 = lim.try_hold();
        if (!slot2) {
            return 1;
        }

        auto timed_out = lim.hold_in(10ms);
        if (timed_out || timed_out.error() != mthread::errc::timed_out) {
            return 1;
        }

        slot1.release();
        auto slot3 = lim.hold_in(20ms);
        if (!slot3) {
            return 1;
        }
        std::println("[03] Limit enforced 2 concurrent slots");
    }

    // 3. Event: manual-reset signal with await / await_in semantics.
    {
        mthread::event ev;
        if (auto r = ev.await_in(10ms); r || r.error() != mthread::errc::timed_out) {
            return 1;
        }

        mthread::stop_source src;
        src.request_stop();
        if (auto r = ev.await(src.token()); r || r.error() != mthread::errc::cancelled) {
            return 1;
        }

        ev.set();
        if (!ev.is_set() || !ev.await()) {
            return 1;
        }
        ev.reset();
        if (auto r = ev.await_in(5ms); r || r.error() != mthread::errc::timed_out) {
            return 1;
        }
        std::println("[03] Event await/set/reset checks passed");
    }

    return 0;
}
