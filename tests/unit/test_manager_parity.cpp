#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mtest;

#if MTHREAD_ENABLE_MANAGER

using namespace std::chrono_literals;

namespace {

// By-hand reproduction of Manager M1 using ONLY public primitives (Manual Parity gate).
struct manual_m1_runtime {
    mthread::worker_pool pool;
    mthread::stop_source root_stop;
    mthread::guarded<std::size_t> in_flight{std::size_t{0}};
    mthread::event idle_event;
    std::atomic<bool> closing{false};

    explicit manual_m1_runtime(std::size_t threads) : pool(threads) { idle_event.set(); }

    void enter() noexcept {
        in_flight.with([this](std::size_t& n) {
            if (n == 0) {
                idle_event.reset();
            }
            ++n;
        });
    }

    void leave() noexcept {
        in_flight.with([this](std::size_t& n) {
            --n;
            if (n == 0) {
                idle_event.set();
            }
        });
    }

    template <typename Fn> auto run(Fn&& fn) {
        using raw_ret = std::invoke_result_t<std::decay_t<Fn>, mthread::stop_token>;
        if (closing.load(std::memory_order_acquire)) {
            return mthread::task<raw_ret>::failed(mthread::errc::closed);
        }
        enter();
        struct guard_t {
            manual_m1_runtime* self;
            explicit guard_t(manual_m1_runtime* s) noexcept : self(s) {}
            ~guard_t() noexcept {
                if (self != nullptr) {
                    self->leave();
                }
            }
            guard_t(const guard_t&) = delete;
            guard_t& operator=(const guard_t&) = delete;
            guard_t(guard_t&& o) noexcept : self(std::exchange(o.self, nullptr)) {}
            guard_t& operator=(guard_t&&) = delete;
        };
        return pool.run([g = guard_t{this}, f = std::decay_t<Fn>(std::forward<Fn>(fn)),
                         rt = root_stop.token()](const mthread::stop_token& task_tok) mutable {
            mthread::stop_source merged;
            merged.link(task_tok);
            merged.link(rt);
            return std::invoke(std::move(f), merged.token());
        });
    }

    [[nodiscard]] mthread::result<void> wait_idle_in(mthread::deadline d) {
        for (;;) {
            if (in_flight.load() == 0) {
                return mthread::ok();
            }
            auto r = idle_event.await_in(d);
            if (!r) {
                return mthread::fail(r.error());
            }
        }
    }

    [[nodiscard]] mthread::result<void> shutdown_in(mthread::deadline d) {
        closing.store(true, std::memory_order_release);
        auto w = wait_idle_in(d);
        if (w) {
            return pool.close();
        }
        (void)root_stop.request_stop();
        (void)pool.stop();
        return mthread::fail(w.error());
    }
};

} // namespace

SUITE_BEGIN("mthread.manager_parity", "[manager][parity]")

TEST("M1 manager behavior matches manual public-primitive composition") {
    // Graceful drain parity.
    {
        mthread::manager mgr{{.compute_threads = 2}};
        manual_m1_runtime raw{2};

        std::atomic<int> mgr_sum{0};
        std::atomic<int> raw_sum{0};
        auto mt = mgr.run([&](const mthread::stop_token&) {
            mgr_sum.fetch_add(10, std::memory_order_relaxed);
            return 10;
        });
        auto rt = raw.run([&](const mthread::stop_token&) {
            raw_sum.fetch_add(10, std::memory_order_relaxed);
            return 10;
        });

        EXPECT_EQ(mgr.shutdown_in(500ms).has_value(), raw.shutdown_in(500ms).has_value());
        EXPECT_EQ(mt.get().value(), rt.get().value());
        EXPECT_EQ(mgr_sum.load(), raw_sum.load());
        EXPECT_EQ(mgr.in_flight(), raw.in_flight.load());

        // Post-shutdown submission fails with errc::closed in both.
        auto m_closed = mgr.run([](const mthread::stop_token&) { return 1; });
        auto r_closed = raw.run([](const mthread::stop_token&) { return 1; });
        EXPECT_EQ(m_closed.state(), r_closed.state());
        EXPECT_EQ(m_closed.get().error(), r_closed.get().error());
    }

    // Timeout forced-stop parity.
    {
        mthread::manager mgr{{.compute_threads = 1}};
        manual_m1_runtime raw{1};

        std::atomic<bool> m_stopped{false};
        std::atomic<bool> r_stopped{false};
        auto mt = mgr.run([&](const mthread::stop_token& tok) {
            (void)tok.sleep(mthread::deadline{500ms});
            m_stopped.store(tok.requested(), std::memory_order_release);
            return 1;
        });
        auto rt = raw.run([&](const mthread::stop_token& tok) {
            (void)tok.sleep(mthread::deadline{500ms});
            r_stopped.store(tok.requested(), std::memory_order_release);
            return 1;
        });

        auto m_sd = mgr.shutdown_in(15ms);
        auto r_sd = raw.shutdown_in(15ms);
        EXPECT_EQ(m_sd.error(), r_sd.error());
        EXPECT_EQ(m_stopped.load(std::memory_order_acquire),
                  r_stopped.load(std::memory_order_acquire));
        EXPECT_EQ(mt.get().value(), rt.get().value());
    }
}

TEST("M2 blocking pool, topology options, and task_class match manual composition") {
    const mthread::manager_options opts{
        .compute_threads = 2,
        .blocking_threads = 1,
        .topology = mthread::topology_policy::partition_cores,
    };
    const auto [comp_opts, block_opts] = mthread::resolve_topology_options(opts);

    auto mgr = mthread::manager::create(opts).value();
    auto cls = mgr.add_class(1).value();

    auto raw_comp = mthread::worker_pool::create(2, comp_opts).value();
    auto raw_block = mthread::worker_pool::create(1, block_opts).value();
    auto raw_lim = mthread::limit::create(1).value();

    mthread::event m_started;
    mthread::event m_release;
    auto m_first = mgr.try_run(cls, [&] {
        m_started.set();
        (void)m_release.await();
        return 7;
    });
    REQUIRE(m_first.has_value());
    EXPECT(m_started.await().has_value());

    mthread::event r_started;
    mthread::event r_release;
    auto raw_permit = raw_lim.try_hold();
    REQUIRE(raw_permit.has_value());
    if (!raw_permit.has_value()) {
        return;
    }
    auto r_first = raw_comp.run([g = std::move(*raw_permit), &r_started, &r_release] {
        r_started.set();
        (void)r_release.await();
        return 7;
    });
    EXPECT(r_started.await().has_value());

    // Both reject a second concurrent admission without blocking.
    EXPECT((mgr.try_run(cls, [] { return 0; }).error() == mthread::errc::would_block));
    EXPECT_FALSE(raw_lim.try_hold().has_value());

    m_release.set();
    r_release.set();
    auto m_bg = mgr.run_blocking([] { return 5; });
    auto r_bg = raw_block.run([] { return 5; });

    EXPECT_EQ(m_first->get().value() + m_bg.get().value(),
              r_first.get().value() + r_bg.get().value());
    EXPECT_EQ(mgr.close().has_value(), raw_comp.close().has_value());
    EXPECT(raw_block.close().has_value());
}

#if MTHREAD_ENABLE_CORO
TEST("M4 manager run(co_task), strand, and async_scope match manual public composition") {
    auto mgr = mthread::manager::create({.compute_threads = 2}).value();
    auto raw_pool = mthread::worker_pool::create(2).value();
    mthread::stop_source raw_root;

    auto make_job = [](int x) -> mthread::co_task<int> { co_return mthread::ok(x * 2); };

    // 1. manager::run(co_task<T>) vs manual make_task_pair + worker_pool.
    auto mgr_t = mgr.run(mthread::priority::high, make_job(21));
    auto [raw_t, completer] = mthread::make_task_pair<int>();
    EXPECT(raw_pool
               .post(mthread::priority::high,
                     [c = std::move(completer), make_job]() mutable {
                         if (c.begin()) {
                             c.set_result(mthread::sync_wait(make_job(21)));
                         }
                     })
               .has_value());
    EXPECT_EQ(mgr_t.get().value(), raw_t.get().value());

    // 2. manager::strand() vs manual strand(raw_pool).
    auto m_strand = mgr.strand();
    mthread::strand r_strand{raw_pool};
    int m_val = 0;
    int r_val = 0;
    EXPECT(m_strand.run([&] { m_val = 9; }).get().has_value());
    EXPECT(r_strand.run([&] { r_val = 9; }).get().has_value());
    EXPECT_EQ(m_val, r_val);

    // 3. manager::async_scope() shutdown vs manual close/cancel_all/cancel_and_wait -> pool.stop().
    auto m_sc = mgr.async_scope();
    mthread::async_scope r_sc{raw_pool, raw_root.token()};
    auto sleeper = []() -> mthread::co_task<void> {
        auto tok = co_await mthread::this_coro::stop_token();
        mthread::async_event ev;
        (void)co_await ev.await(tok);
        co_return mthread::ok();
    };
    EXPECT(m_sc.run(sleeper()).has_value());
    EXPECT(r_sc.run(sleeper()).has_value());

    EXPECT(mgr.stop().has_value());
    (void)raw_root.request_stop();
    r_sc.close();
    r_sc.cancel_all();
    EXPECT(r_sc.cancel_and_wait().has_value());
    EXPECT(raw_pool.stop().has_value());

    EXPECT_EQ(m_sc.active(), r_sc.active());
}
#endif

SUITE_END()

#else

SUITE_BEGIN("mthread.manager_parity", "[manager][parity]")

TEST("mthread.manager disabled") {
    EXPECT(true);
}

SUITE_END()

#endif
