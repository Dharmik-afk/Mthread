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
        if (lk.try_hold()) {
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

    // 3. Event: manual-reset signal with await / await_in and notify_on_stop().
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

        mthread::stop_source wake_src;
        auto wake_hook = mthread::notify_on_stop(wake_src.token(), ev);
        (void)wake_src.request_stop();
        if (!ev.await_in(50ms)) {
            return 1;
        }
        wake_hook.remove();
        std::println("[03] Event await/set/reset and notify_on_stop passed");
    }

    // 4. Writer-preferring rw_lock with concurrent readers and self-re-entry guard.
    {
        mthread::rw_lock rw;
        int shared_value = 0;
        {
            auto wg = rw.hold();
            shared_value = 42;
            if (rw.try_hold_shared()) {
                return 1; // Self-re-entry returns std::nullopt on try_hold_shared().
            }
            wg.release();
        }
        auto r1 = rw.hold_shared();
        auto r2 = rw.try_hold_shared();
        if (r2 || !r1.active() || shared_value != 42) {
            return 1; // Same thread already holds a read guard.
        }
        r1.release();
        auto scoped = mthread::thread_scope([&](mthread::task_scope& s) {
            for (int i = 0; i < 2; ++i) {
                s.run([&rw, &shared_value]() -> mthread::result<void> {
                    auto rg = rw.hold_shared();
                    return (shared_value == 42 && rg.active())
                               ? mthread::ok()
                               : mthread::fail(mthread::errc::misuse);
                });
            }
        });
        if (!scoped) {
            return 1;
        }
        std::println("[03] rw_lock reader/writer checks passed (value={})", shared_value);
    }

    // 5. Latch (single-use), reusable multi-phase barrier, and sharded_counter.
    {
        auto start_latch = mthread::latch::create(2).value();
        auto phase_barrier = mthread::barrier::create(2).value();
        mthread::sharded_counter hits;
        if (start_latch.is_ready()) {
            return 1;
        }

        auto sync_res = mthread::thread_scope([&](mthread::task_scope& s) {
            for (int i = 0; i < 2; ++i) {
                s.run([&start_latch, &phase_barrier, &hits, i]() -> mthread::result<void> {
                    if (auto r = start_latch.arrive_and_await(); !r) {
                        return r;
                    }
                    hits.add(10);
                    if (auto r = phase_barrier.arrive_and_await(); !r) {
                        return r;
                    }
                    hits.add(11);
                    if (i == 0) {
                        phase_barrier.arrive_and_drop();
                        return mthread::ok();
                    }
                    return phase_barrier.arrive_and_await();
                });
            }
        });
        if (!sync_res || !start_latch.is_ready()) {
            return 1;
        }
        const auto observed = hits.load();
        const auto taken = hits.take();
        if (observed != 42 || taken != 42 || hits.load() != 0) {
            return 1;
        }
        std::println("[03] latch, barrier, and sharded_counter passed (total={})", taken);
    }

    return 0;
}
