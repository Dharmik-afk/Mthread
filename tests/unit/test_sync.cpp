#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mtest;

using namespace std::chrono_literals;

namespace {

struct non_default_item {
    explicit non_default_item(int v) noexcept : value(v) {}
    int value;
};

struct non_movable_state {
    int count{0};
    non_movable_state() = default;
    non_movable_state(const non_movable_state&) = delete;
    non_movable_state& operator=(const non_movable_state&) = delete;
    non_movable_state(non_movable_state&&) = delete;
    non_movable_state& operator=(non_movable_state&&) = delete;
};

enum class domain_err : std::uint8_t { bad_value };

} // namespace

SUITE_BEGIN("mthread.sync", "[sync]")

TEST("lock provides RAII exclusion, try_hold, re-entry misuse, timeout, and stop cancellation") {
    mthread::lock lk;
    {
        auto g1 = lk.hold_in(50ms);
        REQUIRE(g1.has_value());
        EXPECT(g1->active());

        // Non-blocking try_hold fails while held (including on the same thread).
        EXPECT_FALSE(lk.try_hold().has_value());

        // Same-thread re-entry on fallible overloads returns misuse.
        mthread::stop_source unused_src;
        auto g2 = lk.hold(unused_src.token());
        EXPECT(!g2 && g2.error() == mthread::errc::misuse);

        auto g3 = lk.hold_in(50ms);
        EXPECT(!g3 && g3.error() == mthread::errc::misuse);

        // Move assignment releases and transfers ownership.
        mthread::lock_guard moved;
        moved = std::move(*g1);
        EXPECT_FALSE(g1->active());
        EXPECT(moved.active());
        moved.release();
        EXPECT_FALSE(moved.active());
    }

    auto tried = lk.try_hold();
    REQUIRE(tried.has_value());
    if (tried.has_value()) {
        tried->release();
    }

    // Contention timeout and stop cancellation from another thread.
    auto held = lk.hold();
    EXPECT(held.active());

    std::thread contender([&] {
        EXPECT_FALSE(lk.try_hold().has_value());

        auto timed = lk.hold_in(10ms);
        EXPECT(!timed && timed.error() == mthread::errc::timed_out);

        mthread::stop_source src;
        std::thread stopper([&] {
            std::this_thread::sleep_for(5ms);
            src.request_stop();
        });
        auto cancelled = lk.hold(src.token());
        EXPECT(!cancelled && cancelled.error() == mthread::errc::cancelled);
        stopper.join();
    });
    contender.join();

    held.release();

    // Completion wins even on expired deadline and pre-stopped token.
    mthread::stop_source stopped;
    stopped.request_stop();
    auto won = lk.hold_in(0ms, stopped.token());
    EXPECT(won.has_value());
}

TEST("guarded protects state with flattening, re-entry misuse, and non-movable support") {
    mthread::guarded<int> counter{10};
    EXPECT_EQ(counter.load(), 10);
    counter.store(20);
    EXPECT_EQ(counter.load(), 20);

    const int doubled = counter.with([](int& v) {
        v += 5;
        return v * 2;
    });
    EXPECT_EQ(doubled, 50);
    EXPECT_EQ(counter.load(), 25);

    // Flattens mthread::result<U>, preserves std::expected<T, E>.
    mthread::stop_source src;
    auto ok_res = counter.with(src.token(), [](int& v) -> mthread::result<int> { return v + 1; });
    EXPECT(ok_res.has_value());
    EXPECT_EQ(*ok_res, 26);

    auto fail_res = counter.with_in(
        50ms, [](int&) -> mthread::result<int> { return mthread::fail(mthread::errc::closed); });
    EXPECT(!fail_res && fail_res.error() == mthread::errc::closed);

    auto dom_res = counter.with_in(50ms, [](int&) -> std::expected<int, domain_err> {
        return std::unexpected{domain_err::bad_value};
    });
    REQUIRE(dom_res.has_value());
    EXPECT(!dom_res->has_value());
    EXPECT((dom_res->error() == domain_err::bad_value));

    // Fallible re-entry reports errc::misuse.
    auto reentry =
        counter.with([&](int&) { return counter.with_in(10ms, [](int& v) { return v; }); });
    EXPECT(!reentry && reentry.error() == mthread::errc::misuse);

    // Move-only guarded works even when T is non-movable.
    mthread::guarded<non_movable_state> pinned;
    auto moved_pinned = std::move(pinned);
    moved_pinned.with([](non_movable_state& s) { s.count = 7; });
    EXPECT_EQ(moved_pinned.with([](non_movable_state& s) { return s.count; }), 7);
}

TEST("limit enforces slot count, create validates, and supports try_hold, timeout, and stop") {
    auto bad = mthread::limit::create(0);
    EXPECT(!bad && bad.error() == mthread::errc::invalid_argument);

    auto lim_res = mthread::limit::create(2);
    REQUIRE(lim_res.has_value());
    auto lim = std::move(*lim_res);

    auto s1 = lim.hold();
    auto s2 = lim.try_hold();
    REQUIRE(s2.has_value());
    EXPECT_FALSE(lim.try_hold().has_value());

    auto s3 = lim.hold_in(10ms);
    EXPECT(!s3 && s3.error() == mthread::errc::timed_out);

    mthread::stop_source src;
    src.request_stop();
    auto cancelled = lim.hold(src.token());
    EXPECT(!cancelled && cancelled.error() == mthread::errc::cancelled);

    // Cancel beats timeout when both are true and no slots are available.
    auto cancel_first = lim.hold_in(0ms, src.token());
    EXPECT(!cancel_first && cancel_first.error() == mthread::errc::cancelled);

    s1.release();
    auto s4 = lim.hold_in(0ms, src.token()); // completion wins
    EXPECT(s4.has_value());
}

TEST("queue supports bounded put/get, non-consuming failure, close draining, and observers") {
    auto bad_q = mthread::queue<int>::create(0);
    EXPECT(!bad_q && bad_q.error() == mthread::errc::invalid_argument);

    auto q_res = mthread::queue<int>::create(2);
    REQUIRE(q_res.has_value());
    auto q = std::move(*q_res);
    EXPECT_EQ(q.capacity(), std::size_t{2});
    EXPECT_EQ(q.size(), std::size_t{0});
    EXPECT_FALSE(q.closed());

    EXPECT(q.put(1).has_value());
    const int two = 2;
    EXPECT(q.put(two).has_value());
    EXPECT_EQ(q.size(), std::size_t{2});
    EXPECT((q.put_in(10ms, 3).error() == mthread::errc::timed_out));

    mthread::stop_source src;
    src.request_stop();
    EXPECT((q.put(3, src.token()).error() == mthread::errc::cancelled));

    q.close();
    EXPECT(q.closed());
    EXPECT((q.put(3).error() == mthread::errc::closed));
    EXPECT_EQ(q.get().value(), 1);
    EXPECT_EQ(q.get_in(0ms, src.token()).value(), 2); // completion wins even on closed+stopped
    EXPECT((q.get().error() == mthread::errc::closed));
    EXPECT_EQ(q.size(), std::size_t{0});

    // Move-only items: failed put_in must leave the caller's object intact.
    mthread::queue<std::unique_ptr<int>> ptr_q(1);
    EXPECT(ptr_q.put(std::make_unique<int>(77)).has_value());

    auto unsent = std::make_unique<int>(88);
    auto timed_put = ptr_q.put_in(5ms, std::move(unsent));
    EXPECT(!timed_put && timed_put.error() == mthread::errc::timed_out);
    // NOLINTNEXTLINE(bugprone-use-after-move) -- failed put_in leaves value untouched
    REQUIRE((unsent != nullptr));
    // NOLINTNEXTLINE(bugprone-use-after-move) -- failed put_in leaves value untouched
    EXPECT_EQ(*unsent, 88);

    // NOLINTNEXTLINE(bugprone-use-after-move) -- failed put_in leaves value untouched
    auto cancel_put = ptr_q.put(std::move(unsent), src.token());
    EXPECT(!cancel_put && cancel_put.error() == mthread::errc::cancelled);
    // NOLINTNEXTLINE(bugprone-use-after-move) -- failed put leaves value untouched
    REQUIRE((unsent != nullptr));

    auto got_ptr = ptr_q.get();
    REQUIRE(got_ptr.has_value());
    EXPECT_EQ(**got_ptr, 77);

    // NOLINTNEXTLINE(bugprone-use-after-move) -- failed put leaves value untouched
    EXPECT(ptr_q.put(std::move(unsent)).has_value());
    // NOLINTNEXTLINE(bugprone-use-after-move) -- verifying move occurred on success
    EXPECT((unsent == nullptr));
    EXPECT_EQ(**ptr_q.get(), 88);

    // Non-default-constructible items
    mthread::queue<non_default_item> nd_q(1);
    EXPECT(nd_q.put(non_default_item{123}).has_value());
    auto got_nd = nd_q.get();
    REQUIRE(got_nd.has_value());
    EXPECT_EQ(got_nd->value, 123);
}

TEST("event handles set, reset, is_set, await timeout, stop cancellation, and shared deadline") {
    mthread::event ev;
    EXPECT_FALSE(ev.is_set());

    auto t_res = ev.await_in(10ms);
    EXPECT(!t_res && t_res.error() == mthread::errc::timed_out);

    mthread::stop_source src;
    src.request_stop();
    auto cancelled = ev.await(src.token());
    EXPECT(!cancelled && cancelled.error() == mthread::errc::cancelled);

    // Cancel beats timeout when both are already true.
    auto cancel_beats = ev.await_in(0ms, src.token());
    EXPECT(!cancel_beats && cancel_beats.error() == mthread::errc::cancelled);

    ev.set();
    EXPECT(ev.is_set());
    EXPECT(ev.await().has_value());
    EXPECT(ev.await_in(0ms, src.token()).has_value()); // completion wins

    ev.reset();
    EXPECT_FALSE(ev.is_set());
    auto after_reset = ev.await_in(5ms);
    EXPECT(!after_reset && after_reset.error() == mthread::errc::timed_out);

    // Shared deadline across multiple waits expires cumulatively.
    mthread::deadline budget = 25ms;
    mthread::lock lk;
    auto held = lk.hold();
    std::thread contender([&] {
        auto r1 = lk.hold_in(budget);
        EXPECT(!r1 && r1.error() == mthread::errc::timed_out);
        EXPECT(budget.expired());
        auto r2 = ev.await_in(budget);
        EXPECT(!r2 && r2.error() == mthread::errc::timed_out);
    });
    contender.join();
    held.release();

    // Huge timeout saturates cleanly without overflow or immediate spurious return.
    std::thread setter([&] {
        std::this_thread::sleep_for(5ms);
        ev.set();
    });
    auto huge_res = ev.await_in(std::chrono::hours{1000000});
    EXPECT(huge_res.has_value());
    setter.join();
}

TEST("event wakes waiters when set and immediately reset") {
    mthread::event ev;
    for (int iter = 0; iter < 10; ++iter) {
        ev.reset();
        std::atomic<bool> waiting{false};
        std::atomic<bool> woken{false};
        std::thread waiter([&] {
            waiting.store(true, std::memory_order_release);
            auto res = ev.await_in(500ms);
            woken.store(res.has_value(), std::memory_order_release);
        });
        while (!waiting.load(std::memory_order_acquire)) {
            mthread::cpu_pause();
        }
        std::this_thread::sleep_for(2ms);
        ev.set();
        ev.reset();
        waiter.join();
        EXPECT(woken.load(std::memory_order_acquire));
    }
}

TEST("rw_lock is writer-preferring, enforces re-entry misuse, and supports cross-thread guard "
     "release") {
    mthread::rw_lock rw;
    mthread::stop_source unused_src;

    // All 4 self-re-entry combinations fail with errc::misuse on fallible overloads.
    {
        auto r1 = rw.hold_shared();
        EXPECT(r1.active());
        EXPECT_FALSE(rw.try_hold().has_value());
        EXPECT_FALSE(rw.try_hold_shared().has_value()); // self already holds shared lock
        EXPECT((rw.hold_shared(unused_src.token()).error() == mthread::errc::misuse));
        EXPECT((rw.hold_shared_in(20ms).error() == mthread::errc::misuse));
        EXPECT((rw.hold(unused_src.token()).error() == mthread::errc::misuse));
        EXPECT((rw.hold_in(20ms).error() == mthread::errc::misuse));

        // Second thread can acquire shared concurrently when no writer is waiting.
        std::thread concurrent_reader([&] {
            auto r2 = rw.try_hold_shared();
            REQUIRE(r2.has_value());
            EXPECT(r2->active());
            EXPECT_FALSE(rw.try_hold().has_value());
        });
        concurrent_reader.join();

        // Moving read_guard to another thread and releasing there releases original owner.
        std::thread releaser([g = std::move(r1)]() mutable { g.release(); });
        releaser.join();
        // NOLINTNEXTLINE(bugprone-use-after-move) -- verifying moved-from guard is inactive
        EXPECT_FALSE(r1.active());
    }

    {
        auto w1 = rw.hold();
        EXPECT(w1.active());
        EXPECT_FALSE(rw.try_hold().has_value());
        EXPECT_FALSE(rw.try_hold_shared().has_value());
        EXPECT((rw.hold(unused_src.token()).error() == mthread::errc::misuse));
        EXPECT((rw.hold_in(20ms).error() == mthread::errc::misuse));
        EXPECT((rw.hold_shared(unused_src.token()).error() == mthread::errc::misuse));
        EXPECT((rw.hold_shared_in(20ms).error() == mthread::errc::misuse));

        mthread::write_guard moved_w;
        moved_w = std::move(w1);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- verifying moved-from guard is inactive
        EXPECT_FALSE(w1.active());
        EXPECT(moved_w.active());
    }

    // Writer-preferring ordering: queued writer acquires before subsequently arriving reader.
    {
        auto r1 = rw.hold_shared();
        std::atomic<bool> writer_started{false};
        std::atomic<bool> reader2_started{false};
        std::mutex order_mtx;
        std::vector<int> order;

        std::thread writer([&] {
            writer_started.store(true, std::memory_order_release);
            auto w = rw.hold();
            {
                std::scoped_lock lk(order_mtx);
                order.push_back(1);
            }
            std::this_thread::sleep_for(5ms);
            w.release();
        });

        while (!writer_started.load(std::memory_order_acquire)) {
            mthread::cpu_pause();
        }
        std::this_thread::sleep_for(5ms);
        EXPECT_FALSE(rw.try_hold_shared().has_value()); // blocked by waiting writer

        std::thread reader2([&] {
            reader2_started.store(true, std::memory_order_release);
            auto r2 = rw.hold_shared();
            std::scoped_lock lk(order_mtx);
            order.push_back(2);
        });

        while (!reader2_started.load(std::memory_order_acquire)) {
            mthread::cpu_pause();
        }
        std::this_thread::sleep_for(5ms);
        r1.release();

        writer.join();
        reader2.join();
        REQUIRE_EQ(order.size(), std::size_t{2});
        EXPECT_EQ(order[0], 1);
        EXPECT_EQ(order[1], 2);
    }

    // Writer timeout wakes blocked readers cleanly without hanging.
    {
        auto r1 = rw.hold_shared();
        std::atomic<bool> writer_started{false};
        std::thread timed_w([&] {
            writer_started.store(true, std::memory_order_release);
            auto w = rw.hold_in(15ms);
            EXPECT(!w && w.error() == mthread::errc::timed_out);
        });
        while (!writer_started.load(std::memory_order_acquire)) {
            mthread::cpu_pause();
        }
        std::this_thread::sleep_for(3ms);
        std::thread blocked_r([&] {
            auto r2 = rw.hold_shared_in(200ms);
            EXPECT(r2.has_value());
        });
        timed_w.join();
        blocked_r.join();
    }

    // Cancel beats timeout when contended; completion wins when free.
    mthread::stop_source stopped;
    stopped.request_stop();
    {
        auto w = rw.hold();
        std::thread contender([&] {
            auto rc = rw.hold_shared_in(0ms, stopped.token());
            EXPECT(!rc && rc.error() == mthread::errc::cancelled);
            auto wc = rw.hold_in(0ms, stopped.token());
            EXPECT(!wc && wc.error() == mthread::errc::cancelled);
        });
        contender.join();
    }
    EXPECT(rw.hold_in(0ms, stopped.token()).has_value());
    EXPECT(rw.hold_shared_in(0ms, stopped.token()).has_value());

    // More than 8 concurrent readers exercise inline -> overflow promotion and backfill.
    constexpr int reader_count = 12;
    mthread::latch all_holding{reader_count};
    mthread::event release_first;
    mthread::event release_rest;
    std::vector<std::thread> readers;
    readers.reserve(reader_count);
    for (int i = 0; i < reader_count; ++i) {
        readers.emplace_back([&, i] {
            auto rg = rw.hold_shared();
            all_holding.count_down();
            if (i < 4) {
                EXPECT(release_first.await().has_value());
            } else {
                EXPECT(release_rest.await().has_value());
            }
            rg.release();
        });
    }
    EXPECT(all_holding.await_in(2s).has_value());
    EXPECT_FALSE(rw.try_hold().has_value());
    release_first.set();
    std::this_thread::sleep_for(5ms);
    EXPECT_FALSE(rw.try_hold().has_value());
    release_rest.set();
    for (auto& t : readers) {
        t.join();
    }
    EXPECT(rw.try_hold().has_value());
}

TEST("latch validates input, fans in count_down, and honors timeout/stop/completion rules") {
    auto bad = mthread::latch::create(-1);
    EXPECT(!bad && bad.error() == mthread::errc::invalid_argument);

    mthread::stop_source stopped;
    stopped.request_stop();

    auto ready = mthread::latch::create(0);
    REQUIRE(ready.has_value());
    EXPECT(ready->await_in(0ms, stopped.token()).has_value()); // completion wins

    auto lat_res = mthread::latch::create(3);
    REQUIRE(lat_res.has_value());
    auto lat = std::move(*lat_res);

    EXPECT((lat.await_in(10ms).error() == mthread::errc::timed_out));
    EXPECT((lat.await_in(0ms, stopped.token()).error() == mthread::errc::cancelled));

    std::atomic<int> arrived{0};
    std::thread w1([&] {
        EXPECT(lat.await_in(500ms).has_value());
        arrived.fetch_add(1, std::memory_order_relaxed);
    });
    std::thread w2([&] {
        EXPECT(lat.await().has_value());
        arrived.fetch_add(1, std::memory_order_relaxed);
    });

    lat.count_down(1);
    std::this_thread::sleep_for(5ms);
    EXPECT_EQ(arrived.load(std::memory_order_relaxed), 0);
    lat.count_down(2);

    w1.join();
    w2.join();
    EXPECT_EQ(arrived.load(std::memory_order_relaxed), 2);
    EXPECT(lat.is_ready());

    // arrive_and_await / arrive_and_await_in: completion wins when final decrement hits zero.
    auto arr_lat = mthread::latch::create(2).value();
    EXPECT_FALSE(arr_lat.is_ready());
    EXPECT((arr_lat.arrive_and_await_in(5ms, 1).error() == mthread::errc::timed_out));
    EXPECT(arr_lat.arrive_and_await_in(0ms, 1, stopped.token()).has_value());
    EXPECT(arr_lat.is_ready());
    EXPECT(arr_lat.arrive_and_await(0).has_value());
}

TEST("barrier supports multi-phase reuse and restores phase count on timeout or cancel") {
    EXPECT((mthread::barrier::create(0).error() == mthread::errc::invalid_argument));
    EXPECT((mthread::barrier::create(-2).error() == mthread::errc::invalid_argument));

    mthread::stop_source stopped;
    stopped.request_stop();

    auto single = mthread::barrier::create(1);
    REQUIRE(single.has_value());
    EXPECT(single->arrive_and_await_in(0ms, stopped.token()).has_value());

    auto bar_res = mthread::barrier::create(3);
    REQUIRE(bar_res.has_value());
    auto bar = std::move(*bar_res);

    // Timeout and cancellation restore remaining count without poisoning the barrier.
    EXPECT((bar.arrive_and_await_in(10ms).error() == mthread::errc::timed_out));
    EXPECT((bar.arrive_and_await_in(50ms, stopped.token()).error() == mthread::errc::cancelled));

    // Reuse across 5 phases with 3 threads.
    std::atomic<int> phase_total{0};
    std::vector<std::thread> workers;
    workers.reserve(3);
    for (int i = 0; i < 3; ++i) {
        workers.emplace_back([&] {
            for (int p = 0; p < 5; ++p) {
                phase_total.fetch_add(1, std::memory_order_relaxed);
                auto res = bar.arrive_and_await_in(500ms);
                EXPECT(res.has_value());
            }
        });
    }
    for (auto& t : workers) {
        t.join();
    }
    EXPECT_EQ(phase_total.load(std::memory_order_relaxed), 15);

    // arrive_and_drop reduces participant count for current and future phases.
    auto drop_bar = mthread::barrier::create(3).value();
    std::thread p1([&] { EXPECT(drop_bar.arrive_and_await_in(500ms).has_value()); });
    std::thread p2([&] { EXPECT(drop_bar.arrive_and_await_in(500ms).has_value()); });
    std::this_thread::sleep_for(5ms);
    drop_bar.arrive_and_drop();
    p1.join();
    p2.join();
    // Now expected == 2; dropping to 1 allows a single caller to pass immediately.
    drop_bar.arrive_and_drop();
    EXPECT(drop_bar.arrive_and_await_in(0ms, stopped.token()).has_value());
}

TEST("sharded_counter aggregates concurrent deltas and supports move transfer") {
    mthread::sharded_counter counter;
    EXPECT_EQ(counter.load(), std::int64_t{0});

    std::vector<std::thread> threads;
    threads.reserve(4);
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&counter, i] {
            for (int k = 0; k < 500; ++k) {
                counter.add(i % 2 == 0 ? 3 : -1);
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }

    auto moved = std::move(counter);
    moved.add(10);
    EXPECT_EQ(moved.load(), std::int64_t{2010});
    EXPECT_EQ(moved.take(), std::int64_t{2010});
    EXPECT_EQ(moved.load(), std::int64_t{0});
}

TEST("notify_on_stop signals live and moved events and safely ignores destroyed events") {
    // Live event wakes waiter without passing stop_token directly to await().
    {
        mthread::stop_source src;
        mthread::event ev;
        auto hook = mthread::notify_on_stop(src.token(), ev);
        EXPECT(hook.valid());
        std::atomic<bool> woken{false};
        std::thread waiter([&] { woken.store(ev.await().has_value(), std::memory_order_release); });
        std::this_thread::sleep_for(5ms);
        EXPECT(src.request_stop());
        waiter.join();
        EXPECT(ev.is_set());
        EXPECT(woken.load(std::memory_order_acquire));
    }

    // Pre-stopped token signals immediately and returns an invalid hook.
    {
        mthread::stop_source src;
        (void)src.request_stop();
        mthread::event ev;
        auto hook = mthread::notify_on_stop(src.token(), ev);
        EXPECT_FALSE(hook.valid());
        EXPECT(ev.is_set());
    }

    // Event destroyed before stop does not dangle or crash.
    {
        mthread::stop_source src;
        mthread::stop_hook hook;
        {
            mthread::event ev;
            hook = mthread::notify_on_stop(src.token(), ev);
            EXPECT(hook.valid());
        }
        EXPECT(src.request_stop());
    }

    // Moved event still receives the stop signal.
    {
        mthread::stop_source src;
        mthread::event ev1;
        auto hook = mthread::notify_on_stop(src.token(), ev1);
        mthread::event ev2 = std::move(ev1);
        EXPECT(src.request_stop());
        EXPECT(ev2.is_set());
    }
}

TEST("spsc_queue enforces exact capacity, drains on close, and handles move-only values") {
    EXPECT((mthread::spsc_queue<int>::create(0).error() == mthread::errc::invalid_argument));

    struct only_move {
        explicit only_move(int x) noexcept : v(x) {}
        only_move(const only_move&) = delete;
        only_move& operator=(const only_move&) = delete;
        only_move(only_move&&) noexcept = default;
        only_move& operator=(only_move&&) noexcept = default;
        int v;
    };

    auto ch = mthread::spsc_queue<only_move>::create(3);
    REQUIRE(ch.has_value());
    auto [tx, rx] = std::move(*ch);
    EXPECT_EQ(tx.capacity(), std::size_t{3});
    EXPECT_EQ(rx.capacity(), std::size_t{3});

    EXPECT((rx.try_get().error() == mthread::errc::would_block));
    EXPECT(tx.try_put(only_move{1}).has_value());
    EXPECT(tx.put_in(5ms, only_move{2}).has_value());
    EXPECT(tx.try_put(only_move{3}).has_value());
    EXPECT((tx.try_put(only_move{4}).error() == mthread::errc::would_block));
    EXPECT((tx.put_in(5ms, only_move{4}).error() == mthread::errc::timed_out));

    mthread::stop_source stop;
    stop.request_stop();
    EXPECT((tx.put_in(50ms, only_move{4}, stop.token()).error() == mthread::errc::cancelled));

    tx.close();
    EXPECT(rx.closed());
    EXPECT((tx.try_put(only_move{5}).error() == mthread::errc::closed));
    // Buffered items drain before closed is reported.
    EXPECT_EQ(rx.try_get().value().v, 1);
    EXPECT_EQ(rx.get_in(5ms).value().v, 2);
    EXPECT_EQ(rx.get().value().v, 3);
    EXPECT((rx.try_get().error() == mthread::errc::closed));
    EXPECT((rx.get_in(5ms).error() == mthread::errc::closed));

    // Concurrent streaming across 1 producer and 1 consumer.
    auto stream = mthread::spsc_queue<int>::create(4).value();
    auto [stx, srx] = std::move(stream);
    constexpr int k_total = 2000;
    std::thread producer([tx_h = std::move(stx)]() mutable {
        for (int i = 1; i <= k_total; ++i) {
            auto r = tx_h.put(i);
            MTHREAD_REQUIRE(r.has_value());
        }
    });
    int expected = 1;
    for (;;) {
        auto item = srx.get();
        if (!item) {
            EXPECT((item.error() == mthread::errc::closed));
            break;
        }
        EXPECT_EQ(*item, expected);
        ++expected;
    }
    producer.join();
    EXPECT_EQ(expected, k_total + 1);
}

TEST("oneshot delivers value once, distinguishes would_block vs closed, and wakes on drop") {
    {
        auto [tx, rx] = mthread::oneshot<std::unique_ptr<int>>::create().value();
        EXPECT((rx.try_get().error() == mthread::errc::would_block));
        EXPECT((rx.get_in(5ms).error() == mthread::errc::timed_out));

        EXPECT(tx.try_put(std::make_unique<int>(99)).has_value());
        EXPECT((tx.try_put(std::make_unique<int>(100)).error() == mthread::errc::would_block));
        // Completion wins even if sender drops immediately.
        tx.close();
        auto val = rx.get();
        REQUIRE(val.has_value());
        EXPECT_EQ(**val, 99);
        EXPECT((rx.try_get().error() == mthread::errc::closed));
    }

    // Dropping sender without putting wakes blocked receiver with errc::closed.
    {
        auto [tx, rx] = mthread::oneshot<int>::create().value();
        std::thread sender([s = std::move(tx)]() mutable {
            std::this_thread::sleep_for(5ms);
            // drop s
        });
        auto r = rx.get_in(500ms);
        sender.join();
        EXPECT((r.error() == mthread::errc::closed));
    }

    // Dropping receiver causes subsequent put to fail with errc::closed.
    {
        auto [tx, rx] = mthread::oneshot<int>::create().value();
        {
            auto dropped = std::move(rx);
            (void)dropped;
        }
        EXPECT(tx.closed());
        EXPECT((tx.try_put(7).error() == mthread::errc::closed));
    }

    // Cancellation beats timeout on pending receiver.
    {
        auto [tx, rx] = mthread::oneshot<int>::create().value();
        mthread::stop_source stop;
        stop.request_stop();
        EXPECT((rx.get_in(50ms, stop.token()).error() == mthread::errc::cancelled));
        (void)tx;
    }
}

TEST("watch avoids lost updates with explicit seen_version and lets updates win over close") {
    auto [tx, rx] = mthread::watch<int>::create(10).value();
    EXPECT_EQ(rx.load(), 10);
    EXPECT_EQ(rx.version(), std::uint64_t{0});

    EXPECT((rx.await_change_in(5ms, 0).error() == mthread::errc::timed_out));

    // Update occurs before await_change is called -> returns immediately without losing update.
    tx.store(20);
    EXPECT_EQ(rx.version(), std::uint64_t{1});
    auto immediate = rx.await_change(0);
    REQUIRE(immediate.has_value());
    EXPECT_EQ(immediate->first, 20);
    EXPECT_EQ(immediate->second, std::uint64_t{1});

    // Update wins over close when seen_version is behind.
    tx.store(30);
    tx.close();
    EXPECT(rx.closed());
    auto after_close = rx.await_change(1);
    REQUIRE(after_close.has_value());
    EXPECT_EQ(after_close->first, 30);
    EXPECT_EQ(after_close->second, std::uint64_t{2});
    EXPECT((rx.await_change(2).error() == mthread::errc::closed));

    // Concurrent producer wakes waiting receiver.
    auto [tx2, rx2] = mthread::watch<int>::create(0).value();
    std::thread updater([s = std::move(tx2)]() mutable {
        std::this_thread::sleep_for(5ms);
        s.store(77);
    });
    auto changed = rx2.await_change_in(500ms, 0);
    updater.join();
    REQUIRE(changed.has_value());
    EXPECT_EQ(changed->first, 77);
    EXPECT_EQ(changed->second, std::uint64_t{1});
}

TEST("spsc_queue rejects overflow capacity and rw_lock try_hold respects waiting writers") {
    constexpr std::size_t k_too_big = (std::numeric_limits<std::size_t>::max() >> 1U) + 2U;
    auto bad = mthread::spsc_queue<int>::create(k_too_big);
    EXPECT(!bad && bad.error() == mthread::errc::invalid_argument);

    mthread::rw_lock rw;
    auto reader = rw.hold_shared();
    std::atomic<bool> writer_waiting{false};
    std::thread w([&] {
        writer_waiting.store(true, std::memory_order_release);
        auto wg = rw.hold();
        EXPECT(wg.active());
    });
    while (!writer_waiting.load(std::memory_order_acquire)) {
        mthread::cpu_pause();
    }
    std::this_thread::sleep_for(5ms);
    EXPECT_FALSE(rw.try_hold().has_value());
    reader.release();
    w.join();

#if !MTHREAD_NO_EXCEPTIONS
    struct maybe_throw {
        int val{0};
        explicit maybe_throw(int v) : val(v) {}
        // NOLINTNEXTLINE(bugprone-exception-escape,performance-noexcept-move-constructor)
        maybe_throw(maybe_throw&& other) : val(other.val) {
            if (other.val < 0) {
                throw std::runtime_error("boom");
            }
        }
        maybe_throw(const maybe_throw& other) : val(other.val) {
            if (other.val < 0) {
                throw std::runtime_error("boom");
            }
        }
    };
    auto [otx, orx] = mthread::oneshot<maybe_throw>::create().value();
    bool threw = false;
    try {
        (void)otx.try_put(maybe_throw{-1});
    } catch (const std::runtime_error&) {
        threw = true;
    }
    EXPECT(threw);
    EXPECT(otx.try_put(maybe_throw{42}).has_value());
    auto got = orx.try_get();
    REQUIRE(got.has_value());
    EXPECT_EQ(got->val, 42);
#endif
}

SUITE_END()
