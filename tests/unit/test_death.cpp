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

    return 0;
}
