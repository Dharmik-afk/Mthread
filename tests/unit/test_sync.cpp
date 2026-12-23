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

} // namespace

SUITE_BEGIN("mthread.sync", "[sync]")

TEST("lock provides RAII exclusion, misuse detection, timeout, and stop cancellation") {
    auto lk = mthread::make_lock();
    {
        auto g1 = lk.hold({.timeout = 50ms});
        REQUIRE(g1.has_value());
        EXPECT(g1->active());

        // Same-thread double hold returns misuse.
        auto g2 = lk.hold({.timeout = 50ms});
        EXPECT(!g2 && g2.error() == mthread::errc::misuse);

        // Move assignment releases and transfers ownership.
        mthread::lock_guard moved;
        moved = std::move(*g1);
        EXPECT_FALSE(g1->active());
        EXPECT(moved.active());
        moved.release();
        EXPECT_FALSE(moved.active());
    }

    // Contention timeout and stop cancellation from another thread.
    auto held = lk.hold();
    REQUIRE(held.has_value());

    std::thread contender([&] {
        auto timed = lk.hold({.timeout = 10ms});
        EXPECT(!timed && timed.error() == mthread::errc::timed_out);

        mthread::stop_source src;
        std::thread stopper([&] {
            std::this_thread::sleep_for(5ms);
            src.request_stop();
        });
        auto cancelled = lk.hold({.stop = src.token()});
        EXPECT(!cancelled && cancelled.error() == mthread::errc::cancelled);
        stopper.join();
    });
    contender.join();

    held->release();
    auto reacquired = lk.hold({.timeout = 10ms});
    EXPECT(reacquired.has_value());
}

TEST("limit enforces slot count, validates arguments, and supports timeouts and stops") {
    auto bad = mthread::make_limit(0);
    EXPECT(!bad && bad.error() == mthread::errc::invalid_argument);

    auto lim_res = mthread::make_limit(2);
    REQUIRE(lim_res.has_value());
    const auto& lim = *lim_res;

    auto s1 = lim.hold();
    auto s2 = lim.hold();
    REQUIRE(s1 && s2);

    auto s3 = lim.hold({.timeout = 10ms});
    EXPECT(!s3 && s3.error() == mthread::errc::timed_out);

    mthread::stop_source src;
    src.request_stop();
    auto cancelled = lim.hold({.stop = src.token()});
    EXPECT(!cancelled && cancelled.error() == mthread::errc::cancelled);

    s1->release();
    auto s4 = lim.hold({.timeout = 20ms});
    EXPECT(s4.has_value());
}

TEST("queue supports bounded put/get, close draining, move-only and non-default types") {
    auto bad_q = mthread::make_queue<int>(0);
    EXPECT(!bad_q && bad_q.error() == mthread::errc::invalid_argument);

    auto q_res = mthread::make_queue<int>(2);
    REQUIRE(q_res.has_value());
    const auto& q = *q_res;

    EXPECT(q.put(1).has_value());
    EXPECT(q.put(2).has_value());
    EXPECT((q.put(3, {.timeout = 10ms}).error() == mthread::errc::timed_out));

    mthread::stop_source src;
    src.request_stop();
    EXPECT((q.put(3, {.stop = src.token()}).error() == mthread::errc::cancelled));

    q.close();
    EXPECT((q.put(3).error() == mthread::errc::closed));
    EXPECT_EQ(q.get().value(), 1);
    EXPECT_EQ(q.get().value(), 2);
    EXPECT((q.get().error() == mthread::errc::closed));

    // Move-only items
    auto ptr_q = mthread::make_queue<std::unique_ptr<int>>(2).value();
    EXPECT(ptr_q.put(std::make_unique<int>(77)).has_value());
    auto got_ptr = ptr_q.get();
    REQUIRE(got_ptr.has_value());
    EXPECT_EQ(**got_ptr, 77);

    // Non-default-constructible items
    auto nd_q = mthread::make_queue<non_default_item>(1).value();
    EXPECT(nd_q.put(non_default_item{123}).has_value());
    auto got_nd = nd_q.get();
    REQUIRE(got_nd.has_value());
    EXPECT_EQ(got_nd->value, 123);
}

TEST("event handles set, reset, timeout false, and stop cancellation") {
    auto ev = mthread::make_event();
    auto t_res = ev.wait({.timeout = 10ms});
    REQUIRE(t_res.has_value());
    EXPECT_FALSE(*t_res);

    mthread::stop_source src;
    src.request_stop();
    auto cancelled = ev.wait({.stop = src.token()});
    EXPECT(!cancelled && cancelled.error() == mthread::errc::cancelled);

    ev.set();
    auto set_res = ev.wait();
    REQUIRE(set_res.has_value());
    EXPECT(*set_res);

    ev.reset();
    auto after_reset = ev.wait({.timeout = 5ms});
    REQUIRE(after_reset.has_value());
    EXPECT_FALSE(*after_reset);

    // Huge timeout saturates cleanly without overflow or immediate spurious return.
    std::thread setter([&] {
        std::this_thread::sleep_for(5ms);
        ev.set();
    });
    auto huge_res = ev.wait({.timeout = std::chrono::hours{1000000}});
    REQUIRE(huge_res.has_value());
    EXPECT(*huge_res);
    setter.join();
}

TEST("event wakes waiters when set and immediately reset") {
    auto ev = mthread::make_event();
    for (int iter = 0; iter < 10; ++iter) {
        ev.reset();
        std::atomic<bool> waiting{false};
        std::atomic<bool> woken{false};
        std::thread waiter([&] {
            waiting.store(true, std::memory_order_release);
            auto res = ev.wait({.timeout = 500ms});
            woken.store(res.has_value() && *res, std::memory_order_release);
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
