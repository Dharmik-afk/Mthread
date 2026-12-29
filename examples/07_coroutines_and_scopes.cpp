#include <mthread/macros.hpp>

import std;
import mthread;

using namespace std::chrono_literals;

#if MTHREAD_ENABLE_CORO

namespace {

mthread::co_task<int> compute_pipeline(int seed) {
    mthread::async_event gate;
    gate.set();
    MTHREAD_CO_TRY_VOID(co_await gate.await());

    auto doubled = [](int v) -> mthread::co_task<int> { co_return mthread::ok(v * 2); };
    auto chained = mthread::then(doubled(seed), [](int v) { return v + 2; });
    MTHREAD_CO_TRY(ans, co_await std::move(chained));
    co_return mthread::ok(ans);
}

#if MTHREAD_ENABLE_MANAGER
mthread::co_task<void> background_loop(mthread::async_event& started) {
    auto tok = co_await mthread::this_coro::stop_token();
    started.set();
    mthread::async_event never_set;
    (void)co_await never_set.await(tok);
    co_return mthread::ok();
}
#endif

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape) -- example checks invariants via MTHREAD_REQUIRE
int main() {
    auto pipe_res = mthread::sync_wait(compute_pipeline(20));
    MTHREAD_REQUIRE(pipe_res.has_value() && *pipe_res == 42);

    mthread::stream<int> ch{4};
    auto producer = [&]() -> mthread::co_task<void> {
        MTHREAD_CO_TRY_VOID(co_await ch.put(10));
        MTHREAD_CO_TRY_VOID(co_await ch.put(32));
        ch.close();
        co_return mthread::ok();
    };
    auto consumer = [&]() -> mthread::co_task<int> {
        int sum = 0;
        for (;;) {
            auto item = co_await ch.get();
            if (!item) {
                break;
            }
            sum += *item;
        }
        co_return mthread::ok(sum);
    };
    auto both = mthread::sync_wait(mthread::when_all(producer(), consumer()));
    MTHREAD_REQUIRE(both.has_value());
    const int stream_sum = std::get<1>(*both);
    MTHREAD_REQUIRE(stream_sum == 42);

    // Async lock, async limit, strand serialization, transfer(), when_any(), and co_await task<T>.
    mthread::worker_pool pool{2};
    auto serial = mthread::strand::create(pool).value();
    mthread::async_lock alock;
    auto alimit = mthread::async_limit::create(1).value();
    int guarded_total = 0;

    auto async_sync_job = [&]() -> mthread::co_task<int> {
        MTHREAD_CO_TRY(lg, co_await alock.hold());
        MTHREAD_CO_TRY(pm, co_await alimit.hold());
        co_await serial.schedule();
        guarded_total += 21;
        pm.release();
        lg.release();
        auto bg_task = pool.run([] { return 21; });
        MTHREAD_CO_TRY(bg_val, co_await std::move(bg_task));
        co_return mthread::ok(guarded_total + bg_val);
    };
    auto transferred = mthread::sync_wait(mthread::transfer(async_sync_job(), serial));
    MTHREAD_REQUIRE(transferred.has_value() && *transferred == 42);

    mthread::async_event winner_gate;
    auto slow_branch = [&]() -> mthread::co_task<int> {
        auto tok = co_await mthread::this_coro::stop_token();
        (void)co_await winner_gate.await(tok);
        co_return mthread::ok(1);
    };
    auto fast_branch = []() -> mthread::co_task<int> { co_return mthread::ok(7); };
    auto any_res = mthread::sync_wait(mthread::when_any(slow_branch(), fast_branch()));
    MTHREAD_REQUIRE(any_res.has_value() && any_res->first == 1 &&
                    std::get<1>(any_res->second) == 7);
    MTHREAD_REQUIRE(pool.close().has_value());

#if MTHREAD_ENABLE_MANAGER
    // Manager M4: use shutdown_in(deadline) for managers owning endless-loop scopes
    // (close() waits indefinitely for live scopes before closing pools).
    auto mgr = mthread::manager::create({.compute_threads = 2}).value();
    auto mgr_val = mgr.run(compute_pipeline(20));
    MTHREAD_REQUIRE(mgr_val.get().value() == 42);

    mthread::async_event started;
    auto wait_started = [&]() -> mthread::co_task<void> { co_return co_await started.await(); };
    {
        auto sc = mgr.async_scope();
        MTHREAD_REQUIRE(sc.run(background_loop(started)).has_value());
        MTHREAD_REQUIRE(mthread::sync_wait(wait_started()).has_value());
        auto sd = mgr.shutdown_in(20ms);
        MTHREAD_REQUIRE(!sd && sd.error() == mthread::errc::timed_out);
        MTHREAD_REQUIRE(sc.active() == 0);
    }

    // By-hand parity using public make_task_pair() + worker_pool.
    auto raw_pool = mthread::worker_pool::create(2).value();
    auto [manual_task, completer] = mthread::make_task_pair<int>();
    MTHREAD_REQUIRE(raw_pool
                        .post([c = std::move(completer)]() mutable {
                            auto r = mthread::sync_wait(compute_pipeline(20));
                            c.set_result(std::move(r));
                        })
                        .has_value());
    MTHREAD_REQUIRE(manual_task.get().value() == 42);
    MTHREAD_REQUIRE(raw_pool.close().has_value());

    std::println("[07] pipeline={} stream={} strand_sync={} any={} manager_manual_parity=ok",
                 *pipe_res, stream_sum, *transferred, std::get<1>(any_res->second));
#else
    std::println("[07] pipeline={} stream={} strand_sync={} any={}", *pipe_res, stream_sum,
                 *transferred, std::get<1>(any_res->second));
#endif
    return 0;
}

#else

// NOLINTNEXTLINE(bugprone-exception-escape) -- example entry point
int main() {
    std::println("[07] mthread.coro disabled (MTHREAD_ENABLE_CORO=OFF)");
    return 0;
}

#endif
