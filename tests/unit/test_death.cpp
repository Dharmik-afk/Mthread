#include <mthread/macros.hpp>

import std;
import mthread;

// NOLINTNEXTLINE(bugprone-exception-escape) -- pure termination test harness
int main(int argc, char** argv) {
    if (argc < 2) {
        return 0;
    }
    const std::string_view test_case{argv[1]};

    if (test_case == "lock_hold_reentry") {
        mthread::lock lk;
        [[maybe_unused]] auto g1 = lk.hold();
        [[maybe_unused]] auto g2 = lk.hold();
        return 0;
    }
    if (test_case == "guarded_with_reentry") {
        mthread::guarded<int> g{1};
        (void)g.with([&](int&) { return g.load(); });
        return 0;
    }
    if (test_case == "limit_zero") {
        [[maybe_unused]] mthread::limit lim{0};
        return 0;
    }
    if (test_case == "queue_zero") {
        [[maybe_unused]] mthread::queue<int> q{0};
        return 0;
    }
    if (test_case == "moved_from_lock") {
        mthread::lock a;
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto g = a.hold();
        (void)b;
        return 0;
    }
    if (test_case == "moved_from_pool") {
        mthread::worker_pool a{1};
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto st = a.state();
        (void)b;
        return 0;
    }
    if (test_case == "moved_from_task") {
        auto a = mthread::spawn([] {});
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] bool done = a.done();
        (void)b.get();
        return 0;
    }
    if (test_case == "rw_lock_read_reentry") {
        mthread::rw_lock rw;
        [[maybe_unused]] auto r1 = rw.hold_shared();
        [[maybe_unused]] auto r2 = rw.hold_shared();
        return 0;
    }
    if (test_case == "rw_lock_write_reentry") {
        mthread::rw_lock rw;
        [[maybe_unused]] auto w1 = rw.hold();
        [[maybe_unused]] auto w2 = rw.hold();
        return 0;
    }
    if (test_case == "rw_lock_read_to_write_reentry") {
        mthread::rw_lock rw;
        [[maybe_unused]] auto r1 = rw.hold_shared();
        [[maybe_unused]] auto w1 = rw.hold();
        return 0;
    }
    if (test_case == "rw_lock_write_to_read_reentry") {
        mthread::rw_lock rw;
        [[maybe_unused]] auto w1 = rw.hold();
        [[maybe_unused]] auto r1 = rw.hold_shared();
        return 0;
    }
    if (test_case == "latch_negative") {
        [[maybe_unused]] mthread::latch lat{-1};
        return 0;
    }
    if (test_case == "latch_over_countdown") {
        mthread::latch lat{1};
        lat.count_down(2);
        return 0;
    }
    if (test_case == "barrier_zero") {
        [[maybe_unused]] mthread::barrier bar{0};
        return 0;
    }
    if (test_case == "barrier_drop_past_zero") {
        mthread::barrier bar{1};
        bar.arrive_and_drop();
        bar.arrive_and_drop();
        return 0;
    }
    if (test_case == "moved_from_rw_lock") {
        mthread::rw_lock a;
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto g = a.hold();
        (void)b;
        return 0;
    }
    if (test_case == "moved_from_sharded_counter") {
        mthread::sharded_counter a;
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        a.add(1);
        (void)b;
        return 0;
    }
    if (test_case == "fail_errc_ok") {
        (void)mthread::fail(mthread::errc::ok);
        return 0;
    }
    if (test_case == "fail_error_ok") {
        (void)mthread::fail(mthread::error{});
        return 0;
    }
#if MTHREAD_ENABLE_MEMORY
    if (test_case == "moved_from_slab_allocator") {
        mthread::slab_allocator a{8};
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] void* p = a.allocate(64);
        (void)b;
        return 0;
    }
    if (test_case == "moved_from_ebr_domain") {
        mthread::ebr_domain a;
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto g = a.pin();
        (void)b;
        return 0;
    }
    if (test_case == "moved_from_hazard_domain") {
        mthread::hazard_domain a;
        auto b = std::move(a);
        std::atomic<int*> slot{nullptr};
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto g = a.protect(slot);
        (void)b;
        return 0;
    }
#endif
    if (test_case == "moved_from_spsc_sender") {
        auto [a, rx] = mthread::spsc_queue<int>::create(1).value();
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto r = a.try_put(1);
        (void)b;
        (void)rx;
        return 0;
    }
    if (test_case == "moved_from_oneshot_receiver") {
        auto [tx, a] = mthread::oneshot<int>::create().value();
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto r = a.try_get();
        (void)b;
        (void)tx;
        return 0;
    }
    if (test_case == "moved_from_watch_sender") {
        auto [a, rx] = mthread::watch<int>::create(1).value();
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        a.store(2);
        (void)b;
        (void)rx;
        return 0;
    }
#if MTHREAD_ENABLE_SIM
    if (test_case == "moved_from_sim_scheduler") {
        mthread::sim_scheduler a{1};
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto s = a.seed();
        (void)b;
        return 0;
    }
    if (test_case == "moved_from_sim_task") {
        mthread::sim_scheduler sched{1};
        auto a = sched.run([] { return 1; });
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] bool d = a.done();
        (void)b.get();
        return 0;
    }
#if MTHREAD_ENABLE_MANAGER
    if (test_case == "moved_from_sim_manager") {
        mthread::sim_manager a{1};
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto n = a.in_flight();
        (void)b;
        return 0;
    }
#endif
#endif
#if MTHREAD_ENABLE_CORO
    if (test_case == "moved_from_async_scope") {
        mthread::async_scope a;
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto n = a.active();
        (void)b;
        return 0;
    }
    if (test_case == "moved_from_stream") {
        mthread::stream<int> a{1};
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto r = a.try_get();
        (void)b;
        return 0;
    }
    if (test_case == "moved_from_async_lock") {
        mthread::async_lock a;
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto g = a.try_hold();
        (void)b;
        return 0;
    }
    if (test_case == "moved_from_async_limit") {
        mthread::async_limit a{1};
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto g = a.try_hold();
        (void)b;
        return 0;
    }
    if (test_case == "moved_from_async_event") {
        mthread::async_event a;
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] bool s = a.is_set();
        (void)b;
        return 0;
    }
    if (test_case == "moved_from_strand") {
        mthread::worker_pool pool{1};
        mthread::strand a{pool};
        auto b = std::move(a);
        // NOLINTNEXTLINE(bugprone-use-after-move) -- testing moved-from contract violation
        [[maybe_unused]] auto r = a.post([] {});
        (void)b;
        return 0;
    }
    if (test_case == "async_limit_zero") {
        [[maybe_unused]] mthread::async_limit lim{0};
        return 0;
    }
    if (test_case == "stream_zero") {
        [[maybe_unused]] mthread::stream<int> st{0};
        return 0;
    }
#endif
#if MTHREAD_ENABLE_MANAGER
    if (test_case == "manager_blocking_when_absent") {
        mthread::manager mgr{{.compute_threads = 1}};
        [[maybe_unused]] auto& b = mgr.blocking();
        return 0;
    }
#endif

    return 0;
}
