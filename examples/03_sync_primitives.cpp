import std;
import mthread;

using namespace std::chrono_literals;

// NOLINTNEXTLINE(bugprone-exception-escape) -- example uses std::println and std::make_shared
int main() {
    // 1. Lock: RAII mutual exclusion + same-thread double-hold misuse detection.
    {
        auto lk = mthread::make_lock();
        auto guard = lk.hold({.timeout = 50ms});
        if (!guard) {
            return 1;
        }
        if (auto second = lk.hold({.timeout = 5ms});
            second || second.error() != mthread::errc::misuse) {
            return 1;
        }
        guard->release();
        std::println("[03] Lock acquired, misuse-checked, and released");
    }

    // 2. Limit: bounded concurrency slots (counting semaphore).
    {
        auto lim_res = mthread::make_limit(2);
        if (!lim_res) {
            return 1;
        }
        const auto& lim = *lim_res;

        auto slot1 = lim.hold();
        auto slot2 = lim.hold();
        if (!slot1 || !slot2) {
            return 1;
        }

        auto timed_out = lim.hold({.timeout = 10ms});
        if (timed_out || timed_out.error() != mthread::errc::timed_out) {
            return 1;
        }

        slot1->release();
        auto slot3 = lim.hold({.timeout = 20ms});
        if (!slot3) {
            return 1;
        }
        std::println("[03] Limit enforced 2 concurrent slots");
    }

    // 3. Event: manual-reset signal with timeout-false and stop-cancellation semantics.
    {
        auto ev = mthread::make_event();
        if (auto r = ev.wait({.timeout = 10ms}); !r || *r) {
            return 1;
        }

        mthread::stop_source src;
        src.request_stop();
        if (auto r = ev.wait({.stop = src.token()}); r || r.error() != mthread::errc::cancelled) {
            return 1;
        }

        ev.set();
        if (auto r = ev.wait(); !r || !*r) {
            return 1;
        }
        ev.reset();
        if (auto r = ev.wait({.timeout = 5ms}); !r || *r) {
            return 1;
        }
        std::println("[03] Event wait/set/reset checks passed");
    }

    return 0;
}
