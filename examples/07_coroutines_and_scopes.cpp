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

    std::println("coro pipeline={} stream={} manager_manual_parity=ok", *pipe_res, stream_sum);
#else
    std::println("coro pipeline={} stream={}", *pipe_res, stream_sum);
#endif
    return 0;
}

#else

int main() {
    std::println("mthread.coro disabled (MTHREAD_ENABLE_CORO=OFF)");
    return 0;
}

#endif
