#include <mthread/macros.hpp>

import std;
import mthread;

using namespace std::chrono_literals;

// NOLINTNEXTLINE(bugprone-exception-escape) -- example reports errors via MTHREAD_REQUIRE
int main() {
    // 1. Split lock-free channels (spsc_queue, oneshot, watch).
    auto [spsc_tx, spsc_rx] = mthread::spsc_queue<int>::create(4).value();
    auto [done_tx, done_rx] = mthread::oneshot<int>::create().value();
    auto [cfg_tx, cfg_rx] = mthread::watch<int>::create(1).value();

    (void)spsc_tx.try_put(10);
    (void)spsc_tx.try_put(20);
    spsc_tx.close();
    int spsc_sum = 0;
    while (auto item = spsc_rx.try_get()) {
        spsc_sum += *item;
    }

    (void)done_tx.try_put(spsc_sum);
    cfg_tx.store(2);
    const auto cfg_update = cfg_rx.await_change(0).value();

    // 2. mthread::manager with compute + blocking pools, topology, and admission control.
    auto mgr = mthread::manager::create({
                                            .compute_threads = 2,
                                            .blocking_threads = 1,
                                            .topology = mthread::topology_policy::partition_cores,
                                        })
                   .value();
    auto io_class = mgr.add_class(1).value();

    mthread::event hold_gate;
    mthread::event started;
    auto first = mgr.try_run(io_class,
                             [&] {
                                 started.set();
                                 (void)hold_gate.await();
                                 return 100;
                             })
                     .value();
    (void)started.await();
    const auto blocked = mgr.try_run(io_class, [] { return 200; });
    MTHREAD_REQUIRE(!blocked && blocked.error() == mthread::errc::would_block);
    hold_gate.set();

    auto bg = mgr.run_blocking([] { return 12; });
    const int mgr_total = first.get().value() + bg.get().value();
    MTHREAD_REQUIRE(mgr.wait_idle().has_value());

    // Caller stop_token cancels blocked admission (cancelled > closed > timed_out).
    mthread::event cancel_gate;
    mthread::event cancel_started;
    auto holder = mgr.try_run(io_class,
                              [&] {
                                  cancel_started.set();
                                  (void)cancel_gate.await();
                              })
                      .value();
    (void)cancel_started.await();
    mthread::stop_source cancel_src;
    (void)cancel_src.request_stop();
    const auto cancelled_admit = mgr.run_in(500ms, io_class, cancel_src.token(), [] { return 1; });
    MTHREAD_REQUIRE(!cancelled_admit && cancelled_admit.error() == mthread::errc::cancelled);
    cancel_gate.set();
    MTHREAD_REQUIRE(holder.get().has_value());

    const auto sd = mgr.shutdown_in(500ms);
    MTHREAD_REQUIRE(sd.has_value());

    // 3. By-hand equivalent using only raw public primitives.
    auto [comp_opts, block_opts] = mthread::resolve_topology_options({
        .compute_threads = 2,
        .blocking_threads = 1,
        .topology = mthread::topology_policy::partition_cores,
    });
    auto raw_compute = mthread::worker_pool::create(2, comp_opts).value();
    auto raw_blocking = mthread::worker_pool::create(1, block_opts).value();
    auto raw_lim = mthread::limit::create(1).value();
    auto raw_permit = raw_lim.try_hold();
    MTHREAD_REQUIRE(raw_permit.has_value());
    auto raw_first = raw_compute.run([g = std::move(*raw_permit)] { return 100; });
    auto raw_bg = raw_blocking.run([] { return 12; });
    const int raw_total = raw_first.get().value() + raw_bg.get().value();
    MTHREAD_REQUIRE(raw_compute.close().has_value());
    MTHREAD_REQUIRE(raw_blocking.close().has_value());

    std::println("[05] channels: sum={} oneshot={} watch=({}, v{}) | manager={} manual={}",
                 spsc_sum, done_rx.get().value(), cfg_update.first, cfg_update.second, mgr_total,
                 raw_total);
    return (mgr_total == raw_total) ? 0 : 1;
}
