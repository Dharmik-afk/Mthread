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
    EXPECT((q.put_in(3, 10ms).error() == mthread::errc::timed_out));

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
    auto timed_put = ptr_q.put_in(std::move(unsent), 5ms);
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

SUITE_END()
