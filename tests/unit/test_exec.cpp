#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mthread.os;
import mtest;

using namespace std::chrono_literals;

namespace {

struct non_default_result {
    explicit non_default_result(int v) noexcept : value(v) {}
    int value;
};

enum class parse_err : std::uint8_t { bad_input };

struct scoped_spawn_countdown {
    explicit scoped_spawn_countdown(int n) noexcept {
        mthread::os::set_spawn_failure_countdown_for_test(n);
    }
    ~scoped_spawn_countdown() noexcept { mthread::os::set_spawn_failure_countdown_for_test(-1); }
    scoped_spawn_countdown(const scoped_spawn_countdown&) = delete;
    scoped_spawn_countdown& operator=(const scoped_spawn_countdown&) = delete;
};

} // namespace

SUITE_BEGIN("mthread.exec", "[exec]")

TEST("standalone spawn supports stop_token, single get, domain expected, and RAII cleanup") {
    auto t = mthread::spawn(
        [](const mthread::stop_token& stop, int x) -> mthread::result<int> {
            if (!stop.sleep(10ms)) {
                return mthread::fail(mthread::errc::cancelled);
            }
            return mthread::ok(x * 2);
        },
        21);

    auto r1 = t.get_in(500ms);
    REQUIRE(r1.has_value());
    EXPECT_EQ(*r1, 42);
    EXPECT(t.done());
    EXPECT((t.state() == mthread::task_state::completed));

    // Second get() returns misuse (single consume).
    auto r2 = t.get();
    EXPECT(!r2 && r2.error() == mthread::errc::misuse);

    // Wait timeout on slow task does not consume the result.
    mthread::event slow_gate;
    auto slow = mthread::spawn([&] {
        (void)slow_gate.await();
        return 7;
    });
    auto early = slow.get_in(5ms);
    EXPECT(!early && early.error() == mthread::errc::timed_out);
    EXPECT_FALSE(slow.done());
    slow_gate.set();
    auto final_val = slow.get();
    REQUIRE(final_val.has_value());
    EXPECT_EQ(*final_val, 7);

    // Void task is also single-consume on get().
    auto void_task = mthread::spawn([] {});
    EXPECT(void_task.get().has_value());
    auto void_again = void_task.get();
    EXPECT(!void_again && void_again.error() == mthread::errc::misuse);

    // std::expected<int, domain_err> is NOT unwrapped by spawn().
    auto dom_task = mthread::spawn(
        []() -> std::expected<int, parse_err> { return std::unexpected{parse_err::bad_input}; });
    auto dom_res = dom_task.get();
    REQUIRE(dom_res.has_value());
    EXPECT((dom_task.state() == mthread::task_state::completed));
    EXPECT(!dom_res->has_value());
    EXPECT((dom_res->error() == parse_err::bad_input));

    // Move-only callable, move-only argument, move-only return value.
    auto mv_task = mthread::spawn(
        [capture = std::make_unique<int>(10)](std::unique_ptr<int> arg) -> std::unique_ptr<int> {
            return std::make_unique<int>(*capture + *arg);
        },
        std::make_unique<int>(32));
    auto mv_res = mv_task.get();
    REQUIRE(mv_res.has_value());
    EXPECT_EQ(**mv_res, 42);
    auto mv_res2 = mv_task.get();
    EXPECT(!mv_res2 && mv_res2.error() == mthread::errc::misuse);

    // Non-default-constructible return type.
    auto nd_task = mthread::spawn([] { return non_default_result{77}; });
    auto nd_res = nd_task.get();
    REQUIRE(nd_res.has_value());
    EXPECT_EQ(nd_res->value, 77);

    // Large capture exceeding SBO (heap fallback).
    std::array<int, 32> big{};
    big[0] = 5;
    big[31] = 6;
    auto big_task = mthread::spawn([big] { return big[0] + big[31]; });
    EXPECT_EQ(big_task.get().value(), 11);

    // Dropping standalone task cancels and joins on scope exit.
    std::atomic<bool> cleaned_up{false};
    {
        auto scoped = mthread::spawn([&](const mthread::stop_token& stop) {
            while (!stop.requested()) {
                std::this_thread::sleep_for(2ms);
            }
            cleaned_up.store(true, std::memory_order_release);
        });
        std::this_thread::sleep_for(5ms);
    }
    EXPECT(cleaned_up.load(std::memory_order_acquire));

#if !MTHREAD_NO_EXCEPTIONS
    auto ex_task = mthread::spawn(
        []() -> int { throw mthread::error_exception{mthread::errc::invalid_argument}; });
    auto ex_res = ex_task.get();
    EXPECT(!ex_res && ex_res.error() == mthread::errc::invalid_argument);
    EXPECT((ex_task.state() == mthread::task_state::failed));
#endif
}

TEST("worker_pool runs priorities, timers, post, close, stop, and misuse detection") {
    auto bad_pool = mthread::worker_pool::create(0);
    EXPECT(!bad_pool && bad_pool.error() == mthread::errc::invalid_argument);

    mthread::worker_pool clamped_pool{0};
    EXPECT_EQ(clamped_pool.threads(), std::size_t{1});

    auto pool_res = mthread::worker_pool::create(2);
    REQUIRE(pool_res.has_value());
    auto pool = std::move(*pool_res);
    EXPECT_EQ(pool.threads(), std::size_t{2});
    EXPECT((pool.state() == mthread::pool_state::open));

    auto hi = pool.run(mthread::priority::high, [] { return 10; });
    EXPECT_EQ(hi.get().value_or(0), 10);

    auto delayed = pool.run_after(15ms, [] { return 99; });
    EXPECT_EQ(delayed.get().value_or(0), 99);

    auto past = pool.run_at(mthread::clock::now() - 5ms, [] { return 7; });
    EXPECT_EQ(past.get().value_or(0), 7);

    // Negative run_every returns pre-failed task with invalid_argument.
    auto bad_repeat = pool.run_every(-1ms, [] {});
    EXPECT((bad_repeat.state() == mthread::task_state::failed));
    auto bad_repeat_res = bad_repeat.get();
    EXPECT(!bad_repeat_res && bad_repeat_res.error() == mthread::errc::invalid_argument);

    // Repeating task waits one interval before its first tick (unless interval == 0).
    {
        std::atomic<int> delayed_ticks{0};
        auto delayed_ticker =
            pool.run_every(200ms, [&] { delayed_ticks.fetch_add(1, std::memory_order_relaxed); });
        std::this_thread::sleep_for(20ms);
        EXPECT_EQ(delayed_ticks.load(std::memory_order_relaxed), 0);
        delayed_ticker.cancel();
        auto delayed_end = delayed_ticker.get();
        EXPECT(!delayed_end && delayed_end.error() == mthread::errc::cancelled);
        EXPECT((delayed_ticker.state() == mthread::task_state::cancelled));
        EXPECT_EQ(delayed_ticks.load(std::memory_order_relaxed), 0);
    }

    // Repeating task stays non-final across ticks until cancelled.
    std::atomic<int> ticks{0};
    auto ticker =
        pool.run_every(8ms, [&](const mthread::stop_token& stop) -> mthread::result<void> {
            if (auto c = stop.check(); !c) {
                return c;
            }
            ticks.fetch_add(1, std::memory_order_relaxed);
            return mthread::ok();
        });

    auto mid_wait = ticker.get_in(20ms);
    EXPECT(!mid_wait && mid_wait.error() == mthread::errc::timed_out);
    EXPECT_GE(ticks.load(std::memory_order_relaxed), 1);

    ticker.cancel();
    auto tick_end = ticker.get();
    EXPECT(!tick_end && tick_end.error() == mthread::errc::cancelled);
    EXPECT((ticker.state() == mthread::task_state::cancelled));

    // Fire-and-forget post()
    mthread::event posted_done;
    EXPECT(pool.post([&] { posted_done.set(); }).has_value());
    EXPECT(posted_done.await().has_value());

    // Calling close() from inside a pool task raises misuse.
    auto bad_close = pool.run([&pool]() { return pool.close(); });
    auto bad_res = bad_close.get();
    EXPECT(!bad_res && bad_res.error() == mthread::errc::misuse);

    // Self-wait from inside a pool task raises misuse.
    {
        mthread::lock gate_lk;
        auto gate_guard = gate_lk.hold();
        std::optional<mthread::task<void>> self_task;
        self_task.emplace(pool.run([&]() -> mthread::result<void> {
            auto g = gate_lk.hold();
            return self_task->get();
        }));
        gate_guard.release();
        auto self_res = self_task->get();
        EXPECT(!self_res && self_res.error() == mthread::errc::misuse);
    }

    EXPECT(pool.close().has_value());
    EXPECT((pool.state() == mthread::pool_state::closed));

    auto closed_task = pool.run([] { return 1; });
    EXPECT((closed_task.state() == mthread::task_state::failed));
    auto closed_res = closed_task.get();
    EXPECT(!closed_res && closed_res.error() == mthread::errc::closed);

    auto closed_post = pool.post([] {});
    EXPECT(!closed_post && closed_post.error() == mthread::errc::closed);
}

TEST("dropping unstarted pending pool task cancels immediately without waiting for queue") {
    mthread::worker_pool pool{1};
    mthread::event worker_busy;
    mthread::event release_worker;

    auto blocker = pool.run([&] {
        worker_busy.set();
        (void)release_worker.await();
    });
    REQUIRE(worker_busy.await().has_value());

    std::atomic<bool> second_ran{false};
    {
        auto unstarted = pool.run([&] { second_ran.store(true, std::memory_order_release); });
        EXPECT((unstarted.state() == mthread::task_state::pending));
        // unstarted drops here while the sole worker is still blocked!
    }

    release_worker.set();
    EXPECT(blocker.get().has_value());
    EXPECT(pool.close().has_value());
    EXPECT_FALSE(second_ran.load(std::memory_order_acquire));
}

TEST("worker_pool priority aging promotes long-waiting low priority tasks and stop cancels") {
    mthread::worker_pool pool{1};

    mthread::event gate;
    auto blocker = pool.run([&] { (void)gate.await(); });

    std::vector<int> order;
    mthread::lock order_lk;

    auto t_low = pool.run(mthread::priority::low, [&] {
        auto g = order_lk.hold();
        order.push_back(1);
    });
    std::this_thread::sleep_for(270ms);

    auto t_norm = pool.run(mthread::priority::normal, [&] {
        auto g = order_lk.hold();
        order.push_back(2);
    });

    gate.set();
    EXPECT(t_low.get().has_value());
    EXPECT(t_norm.get().has_value());
    REQUIRE_EQ(order.size(), std::size_t{2});
    EXPECT_EQ(order[0], 1);
    EXPECT_EQ(order[1], 2);

    // Calling stop() from a worker thread requests stop without deadlocking.
    mthread::event gate2;
    mthread::event worker_stopped_called;
    auto running_blocker =
        pool.run([&](const mthread::stop_token& stop) { (void)gate2.await(stop); });
    auto future_task = pool.run_after(10s, [] { return 1; });

    mthread::worker_pool pool2{1};
    EXPECT_FALSE(pool.in_worker());
    EXPECT_FALSE(pool2.in_worker());
    auto self_stopper = pool2.run([&] {
        EXPECT(pool2.in_worker());
        EXPECT_FALSE(pool.in_worker());
        EXPECT(pool2.stop().has_value());
        worker_stopped_called.set();
    });
    EXPECT(worker_stopped_called.await().has_value());
    EXPECT(self_stopper.get().has_value());

    std::this_thread::sleep_for(10ms);
    EXPECT(pool.stop().has_value());
    EXPECT(pool.stop().has_value());
    EXPECT(pool.close().has_value()); // no trailing close needed, but remains idempotent ok()
    EXPECT((pool.state() == mthread::pool_state::closed));
    EXPECT((future_task.state() == mthread::task_state::cancelled));
}

TEST("worker_pool cleans up workers on RAII drop and handles ~worker_pool from own worker") {
    std::atomic<int> done_count{0};
    {
        mthread::worker_pool pool{2};
        EXPECT(pool.post([&done_count] {
                       std::this_thread::sleep_for(10ms);
                       done_count.fetch_add(1, std::memory_order_relaxed);
                   })
                   .has_value());
    }
    EXPECT_EQ(done_count.load(std::memory_order_relaxed), 1);

    // Destroying worker_pool from inside one of its own workers must not deadlock.
    auto owned_pool = std::make_unique<mthread::worker_pool>(2);
    mthread::event posted;
    mthread::event destroyed;
    EXPECT(owned_pool
               ->post([&] {
                   // Wait until post() returns on the main thread before resetting owned_pool.
                   (void)posted.await();
                   owned_pool.reset();
                   destroyed.set();
               })
               .has_value());
    posted.set();
    EXPECT(destroyed.await().has_value());
    std::this_thread::sleep_for(10ms);
}

TEST("dropping standalone task joins thread and finishes capture destruction before return") {
    struct capture_guard {
        std::atomic<bool>* flag;
        explicit capture_guard(std::atomic<bool>* f) noexcept : flag(f) {}
        capture_guard(const capture_guard&) = delete;
        capture_guard& operator=(const capture_guard&) = delete;
        capture_guard(capture_guard&& other) noexcept : flag(std::exchange(other.flag, nullptr)) {}
        capture_guard& operator=(capture_guard&&) = delete;
        ~capture_guard() noexcept {
            if (flag != nullptr) {
                for (int i = 0; i < 50000; ++i) {
                    mthread::cpu_pause();
                }
                flag->store(true, std::memory_order_release);
            }
        }
    };

    std::atomic<bool> destroyed{false};
    {
        auto t = mthread::spawn([g = capture_guard{&destroyed}]() { (void)g.flag; });
        std::this_thread::sleep_for(5ms);
    }
    EXPECT(destroyed.load(std::memory_order_acquire));
}

TEST("worker_pool close cancels queued repeating tasks and scheduled timers") {
    mthread::worker_pool pool{1};
    mthread::event started;
    mthread::event gate;

    auto blocker = pool.run([&] {
        started.set();
        (void)gate.await();
    });
    REQUIRE(started.await().has_value());

    std::atomic<int> ran_count{0};
    auto repeating =
        pool.run_every(5ms, [&] { ran_count.fetch_add(1, std::memory_order_relaxed); });
    auto future_timer = pool.run_after(30s, [] { return 42; });

    auto closer = mthread::spawn([&] { return pool.close(); });
    while (pool.state() != mthread::pool_state::closing) {
        std::this_thread::sleep_for(1ms);
    }
    gate.set();

    EXPECT(closer.get().has_value());
    EXPECT((pool.state() == mthread::pool_state::closed));
    EXPECT((repeating.state() == mthread::task_state::cancelled));
    EXPECT((future_timer.state() == mthread::task_state::cancelled));
    EXPECT_EQ(ran_count.load(std::memory_order_relaxed), 0);
}

TEST("spawn-failure test seam reports errc::resource_exhausted across spawn, pool, and scope") {
    {
        scoped_spawn_countdown fail_now{0};
        auto failed_task = mthread::spawn([] { return 1; });
        EXPECT((failed_task.state() == mthread::task_state::failed));
        auto res = failed_task.get();
        EXPECT(!res && res.error() == mthread::errc::resource_exhausted);
    }

    {
        scoped_spawn_countdown fail_now{0};
        mthread::worker_pool exhausted_pool{2};
        EXPECT_EQ(exhausted_pool.threads(), std::size_t{0});
        EXPECT((exhausted_pool.state() == mthread::pool_state::closed));
        auto sub = exhausted_pool.run([] { return 1; });
        EXPECT((sub.state() == mthread::task_state::failed));
        EXPECT((sub.get().error() == mthread::errc::resource_exhausted));
        auto post_res = exhausted_pool.post([] {});
        EXPECT(!post_res && post_res.error() == mthread::errc::resource_exhausted);
        auto scope_res = exhausted_pool.scope([](mthread::task_scope&) {});
        EXPECT(!scope_res && scope_res.error() == mthread::errc::resource_exhausted);
    }

    {
        scoped_spawn_countdown partial_fail{1};
        mthread::worker_pool partial_pool{3};
        EXPECT_EQ(partial_pool.threads(), std::size_t{1});
        EXPECT((partial_pool.state() == mthread::pool_state::open));
        auto ok_task = partial_pool.run([] { return 7; });
        EXPECT_EQ(ok_task.get().value_or(0), 7);
    }

    {
        scoped_spawn_countdown partial_fail{1};
        auto created = mthread::worker_pool::create(3);
        EXPECT(!created && created.error() == mthread::errc::resource_exhausted);
    }

    {
        scoped_spawn_countdown fail_now{0};
        std::optional<mthread::scoped_task<int>> saved;
        auto sc_res = mthread::thread_scope(
            [&](mthread::task_scope& s) { saved.emplace(s.run([] { return 9; })); });
        EXPECT(!sc_res && sc_res.error() == mthread::errc::resource_exhausted);
        REQUIRE(saved.has_value());
        if (saved.has_value()) {
            EXPECT((saved->state() == mthread::task_state::failed));
            EXPECT((saved->get().error() == mthread::errc::resource_exhausted));
        }
    }
}

TEST("thread_scope and worker_pool::scope manage structured lifetime, errors, and cancellation") {
    // Blocking producer/consumer pipeline on mthread::thread_scope + post-scope inspection.
    mthread::queue<int> jobs{4};
    mthread::guarded<int> sum{0};
    std::optional<mthread::scoped_task<std::expected<int, parse_err>>> dom_handle;

    auto ok_scope = mthread::thread_scope([&](mthread::task_scope& s) {
        s.run([&]() -> mthread::result<void> {
            for (int i = 1; i <= 5; ++i) {
                if (auto r = jobs.put(i); !r) {
                    return std::unexpected{r.error()};
                }
            }
            jobs.close();
            return {};
        });
        s.run([&]() -> mthread::result<void> {
            while (true) {
                auto item = jobs.get();
                if (!item) {
                    if (item.error() == mthread::errc::closed) {
                        return {};
                    }
                    return std::unexpected{item.error()};
                }
                sum.with([&](int& v) { v += *item; });
            }
        });
        dom_handle.emplace(s.run([]() -> std::expected<int, parse_err> {
            return std::unexpected{parse_err::bad_input};
        }));
    });
    EXPECT(ok_scope.has_value());
    EXPECT_EQ(sum.load(), 15);
    REQUIRE(dom_handle.has_value());
    if (dom_handle.has_value()) {
        EXPECT(dom_handle->done());
        auto dom_out = dom_handle->get();
        REQUIRE(dom_out.has_value());
        EXPECT(!dom_out->has_value());
        EXPECT((dom_out->error() == parse_err::bad_input));
    }

    // Scope returns first execution error, ignores errc::cancelled and domain errors.
    auto err_scope = mthread::thread_scope([&](mthread::task_scope& s) {
        s.run([]() -> mthread::result<void> { return mthread::fail(mthread::errc::cancelled); });
        s.run([]() -> mthread::result<void> { return mthread::fail(mthread::errc::timed_out); });
    });
    EXPECT(!err_scope && err_scope.error() == mthread::errc::timed_out);

    // cancel_all() triggers s.token() and stops tasks without failing the scope.
    mthread::event stopped_observed;
    auto cancel_scope = mthread::thread_scope([&](mthread::task_scope& s) {
        s.run([&](const mthread::stop_token& tok) -> mthread::result<void> {
            if (!tok.sleep(5s)) {
                stopped_observed.set();
                return mthread::fail(mthread::errc::cancelled);
            }
            return {};
        });
        std::this_thread::sleep_for(5ms);
        s.cancel_all();
        EXPECT(s.token().requested());
    });
    EXPECT(cancel_scope.has_value());
    EXPECT(stopped_observed.is_set());

    // pool.scope shares pool workers and rejects nested own-worker call with errc::misuse.
    mthread::worker_pool pool{2};
    std::atomic<int> pool_sum{0};
    auto p_scope = pool.scope([&](mthread::task_scope& s) {
        for (int i = 1; i <= 4; ++i) {
            s.run([&, i] { pool_sum.fetch_add(i, std::memory_order_relaxed); });
        }
    });
    EXPECT(p_scope.has_value());
    EXPECT_EQ(pool_sum.load(std::memory_order_relaxed), 10);

    auto nested = pool.run([&] { return pool.scope([](mthread::task_scope&) {}); });
    auto nested_res = nested.get();
    EXPECT(!nested_res && nested_res.error() == mthread::errc::misuse);

#if !MTHREAD_NO_EXCEPTIONS
    // Escaping exception from scope body cancels and joins running tasks before unwinding.
    mthread::event task_started;
    std::atomic<bool> joined_on_unwind{false};
    bool caught = false;
    try {
        (void)mthread::thread_scope([&](mthread::task_scope& s) {
            s.run([&](const mthread::stop_token& tok) {
                task_started.set();
                while (!tok.requested()) {
                    std::this_thread::sleep_for(1ms);
                }
                joined_on_unwind.store(true, std::memory_order_release);
            });
            (void)task_started.await();
            throw mthread::error_exception{mthread::errc::invalid_argument};
        });
    } catch (const mthread::error_exception& ex) {
        caught = (ex.value() == mthread::errc::invalid_argument);
    }
    EXPECT(caught);
    EXPECT(joined_on_unwind.load(std::memory_order_acquire));
#endif
}

TEST("work-stealing pool handles nested fan-out, deque growth, and LIFO non-starvation") {
    // Nested submissions from workers fill the LIFO fast-slot and spill into Chase-Lev deques
    // (exceeding initial capacity 64 to exercise dynamic ring growth + peer stealing).
    mthread::worker_pool pool{4};
    constexpr int parents = 8;
    constexpr int children_per_parent = 32;
    constexpr int expected = parents * children_per_parent;
    mthread::latch done{expected};
    mthread::sharded_counter completed;

    auto spawn_children = [&] {
        for (int c = 0; c < children_per_parent; ++c) {
            EXPECT(pool.post([&] {
                           completed.add(1);
                           done.count_down();
                       })
                       .has_value());
        }
    };
    for (int p = 0; p < parents; ++p) {
        EXPECT(pool.post(spawn_children).has_value());
    }
    EXPECT(done.await_in(5s).has_value());
    EXPECT_EQ(completed.load(), std::int64_t{expected});

    // Verify 3-hop LIFO fast-slot cap prevents a self-submitting chain from starving an external
    // task on a single-worker pool.
    mthread::worker_pool single{1};
    mthread::latch external_ran{1};
    mthread::latch chain_done{1};
    mthread::event chain_started;
    mthread::event external_posted;
    std::atomic<int> hop{0};
    std::atomic<int> external_seen_at_hop{-1};
    std::function<void()> submit_next;
    submit_next = [&] {
        const int cur = hop.fetch_add(1, std::memory_order_relaxed);
        if (cur == 0) {
            chain_started.set();
            (void)external_posted.await();
        }
        if (cur < 10) {
            EXPECT(single.post(submit_next).has_value());
        } else {
            chain_done.count_down();
        }
    };
    EXPECT(single.post(submit_next).has_value());
    REQUIRE(chain_started.await().has_value());
    EXPECT(single
               .post([&] {
                   external_seen_at_hop.store(hop.load(std::memory_order_relaxed),
                                              std::memory_order_relaxed);
                   external_ran.count_down();
               })
               .has_value());
    external_posted.set();
    EXPECT(external_ran.await_in(2s).has_value());
    EXPECT(chain_done.await_in(2s).has_value());
    EXPECT_EQ(external_seen_at_hop.load(std::memory_order_relaxed), 4);
    EXPECT(single.close().has_value());

    // Priority-aware LIFO spill: keeping high-priority item in fast-slot when normal arrives.
    mthread::worker_pool prio_pool{1, {.affinity = mthread::affinity_policy::none}};
    std::vector<int> spill_order;
    mthread::latch spill_done{2};
    std::optional<mthread::task<void>> held_hi;
    auto spill_parent = prio_pool.run([&] {
        held_hi.emplace(prio_pool.run(mthread::priority::high, [&] {
            spill_order.push_back(1);
            spill_done.count_down();
        }));
        EXPECT(prio_pool
                   .post([&] {
                       spill_order.push_back(2);
                       spill_done.count_down();
                   })
                   .has_value());
    });
    EXPECT(spill_done.await_in(2s).has_value());
    EXPECT(spill_parent.get().has_value());
    REQUIRE(held_hi.has_value());
    if (held_hi.has_value()) {
        EXPECT(held_hi->get().has_value());
    }
    REQUIRE_EQ(spill_order.size(), std::size_t{2});
    EXPECT_EQ(spill_order[0], 1);
    EXPECT_EQ(spill_order[1], 2);

    // Opt-in round-robin affinity pool works cleanly.
    auto pinned_res =
        mthread::worker_pool::create(2, {.affinity = mthread::affinity_policy::round_robin});
    REQUIRE(pinned_res.has_value());
    auto pinned_task = pinned_res->run([] { return 99; });
    EXPECT_EQ(pinned_task.get().value_or(0), 99);
}

TEST("scope preserves failed task errors, repeating lvalue callables, and close/stop races") {
    for (int iter = 0; iter < 50; ++iter) {
        mthread::worker_pool pool{2};
        auto sr = pool.scope([](mthread::task_scope& s) {
            auto h = s.run([]() -> mthread::result<void> {
                return mthread::fail(mthread::errc::invalid_argument);
            });
            auto r = h.get();
            EXPECT(!r && r.error() == mthread::errc::invalid_argument);
        });
        EXPECT(!sr && sr.error() == mthread::errc::invalid_argument);
        EXPECT(pool.close().has_value());
    }

    // Lvalue-only callable compiles and runs via repeating_raw_return_t.
    struct lvalue_only_ticker {
        std::atomic<int>* count;
        void operator()() & noexcept { count->fetch_add(1, std::memory_order_relaxed); }
        void operator()() && = delete;
    };
    std::atomic<int> ticks{0};
    {
        mthread::worker_pool pool{1};
        auto rep = pool.run_every(5ms, lvalue_only_ticker{&ticks});
        std::this_thread::sleep_for(25ms);
        rep.cancel();
        EXPECT((rep.get().error() == mthread::errc::cancelled));
        EXPECT(pool.close().has_value());
    }
    EXPECT_GE(ticks.load(std::memory_order_relaxed), 1);

    // Concurrent close() + external stop() drains shards without hanging.
    for (int iter = 0; iter < 20; ++iter) {
        mthread::worker_pool pool{2};
        for (int i = 0; i < 32; ++i) {
            (void)pool.post([] { std::this_thread::sleep_for(1ms); });
        }
        std::thread stopper([&] {
            std::this_thread::yield();
            (void)pool.stop();
        });
        (void)pool.close();
        stopper.join();
    }
}

SUITE_END()
