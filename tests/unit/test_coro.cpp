#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mtest;

#if MTHREAD_ENABLE_CORO

using namespace std::chrono_literals;

namespace {

struct non_default_box {
    explicit non_default_box(int x) noexcept : v(x) {}
    non_default_box(non_default_box&&) noexcept = default;
    non_default_box& operator=(non_default_box&&) noexcept = default;
    non_default_box(const non_default_box&) = delete;
    non_default_box& operator=(const non_default_box&) = delete;
    int v;
};

mthread::co_task<int> ready_value(int v) {
    co_return mthread::ok(v);
}

mthread::co_task<int> chain_step(int remaining) {
    if (remaining == 0) {
        co_return mthread::ok(0);
    }
    MTHREAD_CO_TRY(prev, co_await chain_step(remaining - 1));
    co_return mthread::ok(prev + 1);
}

// Iterative 100k chain using symmetric transfer (constant stack even in Debug).
mthread::co_task<int> deep_loop_chain(int count) {
    int total = 0;
    for (int i = 0; i < count; ++i) {
        MTHREAD_CO_TRY(v, co_await ready_value(1));
        total += v;
    }
    co_return mthread::ok(total);
}

mthread::co_task<void> co_try_void_demo(bool should_fail) {
    auto step = [should_fail]() -> mthread::result<void> {
        return should_fail ? mthread::result<void>{mthread::fail(mthread::errc::closed)}
                           : mthread::ok();
    };
    MTHREAD_CO_TRY_VOID(step());
    co_return mthread::ok();
}

} // namespace

SUITE_BEGIN("mthread.coro", "[coro]")

TEST(
    "co_task supports void, move-only, non-default-constructible, MTHREAD_CO_TRY, and stop_token") {
    EXPECT_GT(mthread::abi::coro_abi_version(), 0);

    auto v_ok = mthread::sync_wait(co_try_void_demo(false));
    EXPECT(v_ok.has_value());
    auto v_err = mthread::sync_wait(co_try_void_demo(true));
    EXPECT_FALSE(v_err.has_value());
    EXPECT((v_err.error() == mthread::errc::closed));

    auto move_coro = []() -> mthread::co_task<non_default_box> {
        co_return mthread::ok(non_default_box{42});
    };
    auto move_res = mthread::sync_wait(move_coro());
    REQUIRE(move_res.has_value());
    EXPECT_EQ(move_res->v, 42);

    mthread::stop_source src;
    (void)src.request_stop();
    auto read_tok = []() -> mthread::co_task<bool> {
        auto tok = co_await mthread::this_coro::stop_token();
        co_return mthread::ok(tok.requested());
    };
    auto tok_res = mthread::sync_wait(read_tok(), src.token());
    REQUIRE(tok_res.has_value());
    EXPECT(*tok_res);

    // Constant-stack 100,000-deep ready co_await chain.
    auto chain_res = mthread::sync_wait(deep_loop_chain(100'000));
    REQUIRE(chain_res.has_value());
    EXPECT_EQ(*chain_res, 100'000);

    // Nested symmetric transfer recursion (moderate depth for Debug stack safety).
    auto nested_res = mthread::sync_wait(chain_step(512));
    REQUIRE(nested_res.has_value());
    EXPECT_EQ(*nested_res, 512);
}

TEST("task_completer and non-blocking co_await task<T> obey first-call-wins and detach rules") {
    // First call wins; second call is a no-op.
    {
        auto [t, c] = mthread::make_task_pair<int>();
        EXPECT((t.try_get().error() == mthread::errc::would_block));
        EXPECT(c.begin());
        c.set_value(77);
        c.set_error(mthread::errc::closed);
        EXPECT_EQ(t.try_get().value(), 77);
        EXPECT((t.try_get().error() == mthread::errc::misuse));
    }

    // Cancel before begin() returns false from begin().
    {
        auto [t, c] = mthread::make_task_pair<int>();
        t.cancel();
        EXPECT_FALSE(c.begin());
        EXPECT((t.try_get().error() == mthread::errc::cancelled));
    }

    // Dropping an unfulfilled completer resolves task with errc::cancelled.
    {
        auto [t, c] = mthread::make_task_pair<int>();
        {
            auto dropped = std::move(c);
            (void)dropped;
        }
        EXPECT((t.try_get().error() == mthread::errc::cancelled));
    }

    // Non-blocking co_await task<T> on a 1-thread pool does not deadlock.
    auto pool = mthread::worker_pool::create(1).value();
    auto [tsk, comp] = mthread::make_task_pair<int>();
    mthread::async_scope sc{pool};
    std::atomic<int> got{0};
    auto waiter = [&](mthread::task<int>& ref) -> mthread::co_task<void> {
        MTHREAD_CO_TRY(v, co_await ref);
        got.store(v, std::memory_order_release);
        co_return mthread::ok();
    };
    EXPECT(sc.run(waiter(tsk)).has_value());
    EXPECT(pool.post([c = std::move(comp)]() mutable {
                   if (c.begin()) {
                       c.set_value(91);
                   }
               })
               .has_value());
    EXPECT(sc.wait_idle_in(500ms).has_value());
    EXPECT_EQ(got.load(std::memory_order_acquire), 91);
    EXPECT(pool.close().has_value());
}

TEST("async_lock, async_limit, async_event, and stream coordinate coroutines cleanly") {
    auto pool = mthread::worker_pool::create(2).value();
    mthread::async_lock lk;
    mthread::async_limit lim{1};
    mthread::async_event ev;
    auto st = mthread::stream<non_default_box>::create(2).value();

    int guarded_sum = 0;
    auto worker = [&]() -> mthread::co_task<void> {
        MTHREAD_CO_TRY(g, co_await lk.hold());
        MTHREAD_CO_TRY(lg, co_await lim.hold());
        guarded_sum += 1;
        (void)g;
        (void)lg;
        co_return mthread::ok();
    };
    auto prod = [&]() -> mthread::co_task<void> {
        MTHREAD_CO_TRY_VOID(co_await st.put(non_default_box{10}));
        MTHREAD_CO_TRY_VOID(co_await st.put(non_default_box{20}));
        MTHREAD_CO_TRY_VOID(co_await st.put(non_default_box{12}));
        st.close();
        ev.set();
        co_return mthread::ok();
    };
    auto cons = [&]() -> mthread::co_task<int> {
        int sum = 0;
        for (;;) {
            auto r = co_await st.get();
            if (!r) {
                if (r.error() == mthread::errc::closed) {
                    break;
                }
                co_return mthread::fail(r.error());
            }
            sum += r->v;
        }
        MTHREAD_CO_TRY_VOID(co_await ev.await());
        co_return mthread::ok(sum);
    };

    mthread::async_scope sc{pool};
    for (int i = 0; i < 8; ++i) {
        EXPECT(sc.run(worker()).has_value());
    }
    EXPECT(sc.wait_idle_in(500ms).has_value());
    EXPECT_EQ(guarded_sum, 8);

    auto res = mthread::sync_wait(mthread::when_all(prod(), cons()));
    REQUIRE(res.has_value());
    EXPECT_EQ(std::get<1>(*res), 42);

    // Timeout and cancellation on async_event.
    mthread::async_event never_ev;
    mthread::stop_source stop_src;
    auto await_ev = [](mthread::async_event& e, mthread::deadline d,
                       mthread::stop_token tok) -> mthread::co_task<void> {
        co_return co_await e.await_in(d, tok);
    };
    auto to_res = mthread::sync_wait(await_ev(never_ev, mthread::deadline{15ms}, stop_src.token()));
    EXPECT_FALSE(to_res.has_value());
    EXPECT((to_res.error() == mthread::errc::timed_out));

    (void)stop_src.request_stop();
    auto cx_res =
        mthread::sync_wait(await_ev(never_ev, mthread::deadline{500ms}, stop_src.token()));
    EXPECT_FALSE(cx_res.has_value());
    EXPECT((cx_res.error() == mthread::errc::cancelled));

    EXPECT(pool.close().has_value());
}

TEST("strand serializes work, respects cooperative budget, and drains inline on closed scheduler") {
    // 1. Strict serialization + budget yield on worker_pool.
    {
        auto pool = mthread::worker_pool::create(4).value();
        auto st = mthread::strand::create(pool, 4).value();
        std::atomic<int> active{0};
        std::atomic<int> max_active{0};
        int count = 0;
        std::vector<mthread::task<void>> tasks;
        tasks.reserve(32);
        for (int i = 0; i < 32; ++i) {
            tasks.push_back(st.run([&] {
                const int now = active.fetch_add(1, std::memory_order_acq_rel) + 1;
                int prev = max_active.load(std::memory_order_relaxed);
                while (now > prev && !max_active.compare_exchange_weak(prev, now)) {
                }
                ++count;
                active.fetch_sub(1, std::memory_order_release);
            }));
        }
        for (auto& t : tasks) {
            EXPECT(t.get().has_value());
        }
        EXPECT_EQ(max_active.load(), 1);
        EXPECT_EQ(count, 32);
        EXPECT(pool.close().has_value());
    }

    // 2. Inline iterative drain when re-post fails (errc::closed / errc::resource_exhausted).
    {
        struct fake_sched {
            int calls{0};
            std::array<std::pair<mthread::coro_scheduler::thunk_t, void*>, 8> pending{};
            std::size_t pending_count{0};
        };
        fake_sched fs;
        mthread::coro_scheduler sched{
            .ctx = &fs,
            .schedule = [](void* ctx, mthread::priority, mthread::coro_scheduler::thunk_t fn,
                           void* arg) noexcept -> mthread::result<void> {
                auto* s = static_cast<fake_sched*>(ctx);
                if (s->calls++ >= 1 || s->pending_count >= s->pending.size()) {
                    return mthread::fail(mthread::errc::closed);
                }
                s->pending[s->pending_count++] = {fn, arg};
                return mthread::ok();
            },
            .schedule_at = nullptr,
            .in_scheduler = nullptr,
        };
        mthread::strand st{sched, 2};
        int ran = 0;
        for (int i = 0; i < 10; ++i) {
            EXPECT(st.post([&] { ++ran; }).has_value());
        }
        while (fs.pending_count > 0) {
            auto [fn, arg] = fs.pending[--fs.pending_count];
            fn(arg, false);
        }
        // None of the 10 posted items were dropped even though re-post returned errc::closed.
        EXPECT_EQ(ran, 10);
    }
}

TEST("combinators when_all, when_any, then, and transfer compose lazily") {
    auto pool = mthread::worker_pool::create(2).value();
    auto a = []() -> mthread::co_task<int> { co_return mthread::ok(15); };
    auto b = []() -> mthread::co_task<int> { co_return mthread::ok(27); };
    auto slow_cancellable = []() -> mthread::co_task<int> {
        auto tok = co_await mthread::this_coro::stop_token();
        mthread::async_event ev;
        (void)co_await ev.await(tok);
        co_return mthread::ok(999);
    };

    auto sum_task = mthread::then(mthread::when_all(a(), b()), [](std::tuple<int, int> tup) {
        return std::get<0>(tup) + std::get<1>(tup);
    });
    auto xfer_task = mthread::transfer(std::move(sum_task), pool);
    EXPECT_EQ(mthread::sync_wait(std::move(xfer_task)).value(), 42);

    auto any_res = mthread::sync_wait(mthread::when_any(a(), slow_cancellable()));
    REQUIRE(any_res.has_value());
    EXPECT_EQ(any_res->first, std::size_t{0});
    EXPECT_EQ(std::get<0>(any_res->second), 15);

    // Self-blocking guards on scheduler worker threads return errc::misuse.
    mthread::async_scope sc{pool};
    mthread::errc wait_err{mthread::errc::ok};
    mthread::errc cancel_err{mthread::errc::ok};
    auto check_misuse = pool.run([&] {
        wait_err = sc.wait_idle_in(10ms).error().code();
        cancel_err = sc.cancel_and_wait().error().code();
    });
    EXPECT(check_misuse.get().has_value());
    EXPECT_EQ(wait_err, mthread::errc::misuse);
    EXPECT_EQ(cancel_err, mthread::errc::misuse);
    EXPECT(pool.close().has_value());
}

TEST("drop-safe coro_scheduler cleans up queued items dropped by worker_pool::stop()") {
    std::atomic<int> dropped_count{0};
    {
        auto pool = mthread::worker_pool::create(1).value();
        mthread::event block;
        mthread::event started;
        auto blocker = pool.run([&] {
            started.set();
            (void)block.await();
        });
        EXPECT(started.await().has_value());

        auto sched = mthread::coro_scheduler::from_pool(pool);
        auto thunk = [](void* arg, bool dropped) noexcept {
            if (dropped) {
                static_cast<std::atomic<int>*>(arg)->fetch_add(1, std::memory_order_release);
            }
        };
        EXPECT(sched.post(mthread::priority::normal, thunk, &dropped_count).has_value());
        block.set();
        (void)pool.stop();
        (void)blocker.get();
    }
    EXPECT_LE(dropped_count.load(std::memory_order_acquire), 1);
}

SUITE_END()

#else

SUITE_BEGIN("mthread.coro", "[coro]")

TEST("mthread.coro disabled") {
    EXPECT(true);
}

SUITE_END()

#endif
