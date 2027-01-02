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

TEST("dropped timers wake stranded timed awaiters as cancelled") {
    // 1. Deterministic fake scheduler dropping a queued timer while coroutine has no stop_token.
    {
        struct fake_sched_state {
            std::array<std::pair<mthread::coro_scheduler::thunk_t, void*>, 4> timers{};
            std::size_t timer_count{0};
            bool closed{false};
        } fs;
        mthread::coro_scheduler fake_sched{
            .ctx = &fs,
            .schedule = [](void* ctx, mthread::priority, mthread::coro_scheduler::thunk_t fn,
                           void* arg) noexcept -> mthread::result<void> {
                auto* s = static_cast<fake_sched_state*>(ctx);
                if (s->closed) {
                    return mthread::fail(mthread::errc::closed);
                }
                fn(arg, false);
                return mthread::ok();
            },
            .schedule_at = [](void* ctx, mthread::time_point, mthread::priority,
                              mthread::coro_scheduler::thunk_t fn,
                              void* arg) noexcept -> mthread::result<void> {
                auto* s = static_cast<fake_sched_state*>(ctx);
                if (s->closed) {
                    return mthread::fail(mthread::errc::closed);
                }
                if (s->timer_count >= s->timers.size()) {
                    return mthread::fail(mthread::errc::resource_exhausted);
                }
                s->timers[s->timer_count++] = {fn, arg};
                return mthread::ok();
            },
            .in_scheduler = nullptr,
        };

        mthread::async_event ev;
        mthread::error observed{};
        bool finished = false;
        auto waiter = [&]() -> mthread::co_task<void> {
            auto r = co_await ev.await_in(1h);
            observed = r.has_value() ? mthread::error{} : r.error();
            finished = true;
            co_return mthread::ok();
        };
        auto task_obj = waiter();
        auto h = task_obj.release_handle();
        h.promise().ctx.sched = fake_sched;
        h.resume();
        REQUIRE_EQ(fs.timer_count, std::size_t{1});
        EXPECT_FALSE(finished);

        fs.closed = true;
        const std::size_t n_timers = fs.timer_count;
        fs.timer_count = 0;
        for (std::size_t i = 0; i < n_timers; ++i) {
            auto [fn, arg] = fs.timers[i];
            fn(arg, true);
        }
        EXPECT(finished);
        EXPECT((observed == mthread::errc::cancelled));
        h.destroy();
        // Post-drop signal must not touch destroyed waiter node (ASan checks UAF).
        ev.set();
    }

    // 2. Real worker_pool::stop() dropping delayed timers across all timed coro primitives.
    {
        auto pool = mthread::worker_pool::create(1).value();
        struct counting_ctx {
            mthread::coro_scheduler base;
            std::atomic<int> armed{0};
        } cctx{.base = mthread::coro_scheduler::from_pool(pool)};
        mthread::coro_scheduler counting_sched{
            .ctx = &cctx,
            .schedule = [](void* ctx, mthread::priority prio, mthread::coro_scheduler::thunk_t fn,
                           void* arg) noexcept -> mthread::result<void> {
                return static_cast<counting_ctx*>(ctx)->base.post(prio, fn, arg);
            },
            .schedule_at = [](void* ctx, mthread::time_point when, mthread::priority prio,
                              mthread::coro_scheduler::thunk_t fn,
                              void* arg) noexcept -> mthread::result<void> {
                auto* cc = static_cast<counting_ctx*>(ctx);
                auto r = cc->base.post_at(when, prio, fn, arg);
                if (r) {
                    cc->armed.fetch_add(1, std::memory_order_release);
                }
                return r;
            },
            .in_scheduler = nullptr,
        };

        mthread::async_event ev;
        mthread::async_lock lk;
        auto lk_guard = lk.try_hold();
        REQUIRE(lk_guard.has_value());
        mthread::async_limit lim{1};
        auto lim_guard = lim.try_hold();
        REQUIRE(lim_guard.has_value());
        mthread::stream<int> empty_s{1};
        mthread::stream<int> full_s{1};
        REQUIRE(full_s.try_put(1).has_value());

        std::array<std::atomic<int>, 5> done{};
        std::array<mthread::error, 5> errs{};

        auto make_waiter = [&](mthread::co_task<void> body) {
            auto h = body.release_handle();
            h.promise().ctx.sched = counting_sched;
            return h;
        };

        auto w_ev = [&]() -> mthread::co_task<void> {
            auto r = co_await ev.await_in(1h);
            errs[0] = r.has_value() ? mthread::error{} : r.error();
            done[0].store(1, std::memory_order_release);
            co_return mthread::ok();
        };
        auto w_lk = [&]() -> mthread::co_task<void> {
            auto r = co_await lk.hold_in(1h);
            errs[1] = r.has_value() ? mthread::error{} : r.error();
            done[1].store(1, std::memory_order_release);
            co_return mthread::ok();
        };
        auto w_lim = [&]() -> mthread::co_task<void> {
            auto r = co_await lim.hold_in(1h);
            errs[2] = r.has_value() ? mthread::error{} : r.error();
            done[2].store(1, std::memory_order_release);
            co_return mthread::ok();
        };
        auto w_get = [&]() -> mthread::co_task<void> {
            auto r = co_await empty_s.get_in(1h);
            errs[3] = r.has_value() ? mthread::error{} : r.error();
            done[3].store(1, std::memory_order_release);
            co_return mthread::ok();
        };
        auto w_put = [&]() -> mthread::co_task<void> {
            auto r = co_await full_s.put_in(1h, 99);
            errs[4] = r.has_value() ? mthread::error{} : r.error();
            done[4].store(1, std::memory_order_release);
            co_return mthread::ok();
        };

        std::array<std::coroutine_handle<>, 5> handles{
            make_waiter(w_ev()),  make_waiter(w_lk()),  make_waiter(w_lim()),
            make_waiter(w_get()), make_waiter(w_put()),
        };

        for (auto h : handles) {
            auto resume = [](void* arg, bool dropped) noexcept {
                if (!dropped) {
                    std::coroutine_handle<>::from_address(arg).resume();
                }
            };
            REQUIRE(
                counting_sched.post(mthread::priority::normal, resume, h.address()).has_value());
        }
        // Barrier on single-worker pool ensures all 5 frames finished suspending and arming timers.
        REQUIRE(pool.run([] {}).get().has_value());
        REQUIRE_EQ(cctx.armed.load(std::memory_order_acquire), 5);

        EXPECT(pool.stop().has_value());

        for (std::size_t i = 0; i < handles.size(); ++i) {
            EXPECT_EQ(done[i].load(std::memory_order_acquire), 1);
            EXPECT((errs[i] == mthread::errc::cancelled));
            handles[i].destroy();
        }
        // Rejected post()/post_at() on a closed pool must NOT invoke the callback.
        int rejected_invoked = 0;
        auto rej_cb = [](void* arg, bool) noexcept { ++(*static_cast<int*>(arg)); };
        EXPECT((counting_sched.post(mthread::priority::normal, rej_cb, &rejected_invoked).error() ==
                mthread::errc::closed));
        EXPECT((counting_sched
                    .post_at(mthread::clock::now() + 1h, mthread::priority::normal, rej_cb,
                             &rejected_invoked)
                    .error() == mthread::errc::closed));
        EXPECT_EQ(rejected_invoked, 0);

        ev.set();
        if (lk_guard) {
            lk_guard->release();
        }
        if (lim_guard) {
            lim_guard->release();
        }
        empty_s.close();
        full_s.close();
    }
}

TEST("timed-out awaiters unlink cleanly before subsequent signals") {
    mthread::async_event ev;
    auto ev_wait = [&]() -> mthread::co_task<void> { co_return co_await ev.await_in(5ms); };
    EXPECT((mthread::sync_wait(ev_wait()).error() == mthread::errc::timed_out));
    ev.set();

    mthread::async_lock lk;
    auto lk_guard = lk.try_hold();
    REQUIRE(lk_guard.has_value());
    auto lk_wait = [&]() -> mthread::co_task<void> {
        auto r = co_await lk.hold_in(5ms);
        co_return r ? mthread::result<void>{mthread::ok()} : mthread::fail(r.error());
    };
    EXPECT((mthread::sync_wait(lk_wait()).error() == mthread::errc::timed_out));
    if (lk_guard) {
        lk_guard->release();
    }

    mthread::async_limit lim{1};
    auto lim_guard = lim.try_hold();
    REQUIRE(lim_guard.has_value());
    auto lim_wait = [&]() -> mthread::co_task<void> {
        auto r = co_await lim.hold_in(5ms);
        co_return r ? mthread::result<void>{mthread::ok()} : mthread::fail(r.error());
    };
    EXPECT((mthread::sync_wait(lim_wait()).error() == mthread::errc::timed_out));
    if (lim_guard) {
        lim_guard->release();
    }

    mthread::stream<int> empty_s{1};
    auto get_wait = [&]() -> mthread::co_task<int> { co_return co_await empty_s.get_in(5ms); };
    EXPECT((mthread::sync_wait(get_wait()).error() == mthread::errc::timed_out));
    EXPECT(empty_s.try_put(7).has_value());
    empty_s.close();

    mthread::stream<int> full_s{1};
    REQUIRE(full_s.try_put(1).has_value());
    auto put_wait = [&]() -> mthread::co_task<void> { co_return co_await full_s.put_in(5ms, 2); };
    EXPECT((mthread::sync_wait(put_wait()).error() == mthread::errc::timed_out));
    EXPECT_EQ(full_s.try_get().value(), 1);
    full_s.close();

    // Destroying a suspended timed awaiter frame directly must also unlink before later signal.
    mthread::async_event ev2;
    auto suspended = [&]() -> mthread::co_task<void> { co_return co_await ev2.await_in(1h); };
    {
        auto c = suspended();
        auto h = c.release_handle();
        h.resume();
        h.destroy();
    }
    ev2.set();
}

TEST("v0.5.4 coro regressions: lazy transfer lifetime, repeating cancel, sync_wait_in, timer err") {
    // 1. Lazy transfer(task, strand) stays valid after strand is destroyed.
    mthread::worker_pool pool{2};
    mthread::co_task<int> lazy = [&] {
        mthread::strand st{pool};
        auto inner = []() -> mthread::co_task<int> { co_return mthread::ok(42); }();
        return mthread::transfer(std::move(inner), st);
    }();
    auto tr = mthread::sync_wait(std::move(lazy));
    REQUIRE(tr.has_value());
    EXPECT_EQ(*tr, 42);

    // 2. Repeating task cancelled by worker_pool::stop() wakes co_await task<void>.
    {
        mthread::worker_pool rep_pool{1};
        auto rep = rep_pool.run_every(1h, [] {});
        auto waiter = [](mthread::task<void>& r) -> mthread::co_task<void> {
            co_return co_await r;
        }(rep);
        std::thread stopper([&] {
            std::this_thread::sleep_for(10ms);
            (void)rep_pool.stop();
        });
        auto wr = mthread::sync_wait(std::move(waiter));
        stopper.join();
        EXPECT(!wr && wr.error() == mthread::errc::cancelled);
    }

    // 3. sync_wait_in preserves task error on race and cancels on pre-bound p.ctx.tok.
    {
        mthread::stop_source bound_src;
        mthread::async_event gate;
        auto inner = [](mthread::async_event& ev) -> mthread::co_task<int> {
            (void)co_await ev.await();
            co_return mthread::fail(mthread::errc::invalid_argument);
        }(gate);
        auto h = inner.release_handle();
        h.promise().ctx.tok = bound_src.token();
        std::thread canceler([&] {
            std::this_thread::sleep_for(10ms);
            (void)bound_src.request_stop();
            gate.set();
        });
        auto r = mthread::sync_wait_in(5s, mthread::co_task<int>{h});
        canceler.join();
        EXPECT(!r && r.error() == mthread::errc::invalid_argument);
    }

    // 4. arm_timer_cell propagates scheduler error (errc::closed) instead of fake errc::timed_out.
    {
        mthread::worker_pool closed_pool{1};
        (void)closed_pool.close();
        auto sched = mthread::coro_scheduler::from_pool(closed_pool);
        mthread::async_event never_set;
        auto timed = [](mthread::async_event& ev) -> mthread::co_task<void> {
            co_return co_await ev.await_in(1h);
        }(never_set);
        auto h = timed.release_handle();
        h.promise().ctx.sched = sched;
        auto r = mthread::sync_wait(mthread::co_task<void>{h});
        EXPECT(!r && r.error() == mthread::errc::closed);
    }

    (void)pool.close();
}

SUITE_END()

#else

SUITE_BEGIN("mthread.coro", "[coro]")

TEST("mthread.coro disabled") {
    EXPECT(true);
}

SUITE_END()

#endif
