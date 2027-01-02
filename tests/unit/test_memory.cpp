#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mtest;

#if MTHREAD_ENABLE_MEMORY

namespace {

struct hp_node {
    std::uint64_t value{0};
    std::atomic<std::uint64_t>* deleted_counter{nullptr};

    explicit hp_node(std::uint64_t v, std::atomic<std::uint64_t>* cnt = nullptr) noexcept
        : value(v), deleted_counter(cnt) {}
};

void delete_hp_node(hp_node* p) noexcept {
    if (p->deleted_counter != nullptr) {
        p->deleted_counter->fetch_add(1, std::memory_order_release);
    }
    delete p;
}

} // namespace

SUITE_BEGIN("mthread.memory", "[memory]")

TEST("memory ABI anchor and slab size classes validate properly") {
    EXPECT_GT(mthread::abi::memory_abi_version(), 0);

    EXPECT(!mthread::slab_allocator::create(0).has_value());
    EXPECT_EQ(mthread::slab_allocator::create(0).error(), mthread::errc::invalid_argument);

    auto alloc_res = mthread::slab_allocator::create(16);
    REQUIRE(alloc_res.has_value());
    auto alloc = std::move(*alloc_res);
    EXPECT_EQ(alloc.blocks_per_page(), std::size_t{16});

    EXPECT_EQ(alloc.allocate(mthread::slab_allocator::max_size_class + 1), nullptr);
    alloc.deallocate(nullptr);

    std::array<void*, 6> blocks{};
    const std::array<std::size_t, 6> sizes{0, 1, 64, 128, 512, 1024};
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        blocks[i] = alloc.allocate(sizes[i]);
        REQUIRE(static_cast<bool>(blocks[i]));
        EXPECT_EQ(reinterpret_cast<std::uintptr_t>(blocks[i]) % alignof(std::max_align_t),
                  std::uintptr_t{0});
        std::memset(blocks[i], static_cast<int>(0xA0 + i), sizes[i] == 0 ? 1 : sizes[i]);
    }
    for (void* p : blocks) {
        alloc.deallocate(p);
    }
}

TEST("slab allocator handles cross-thread MPSC remote frees and exited owner arenas") {
    mthread::slab_allocator alloc{32};
    mthread::queue<void*> handoff{128};

    // Allocate on a thread that exits before the remote threads free the blocks.
    auto producer = mthread::spawn([&] {
        for (int i = 0; i < 64; ++i) {
            void* p = alloc.allocate(128);
            MTHREAD_REQUIRE(p != nullptr);
            std::memset(p, i & 0x7F, 128);
            auto r = handoff.put(p);
            MTHREAD_REQUIRE(r.has_value());
        }
        handoff.close();
    });

    std::atomic<int> freed{0};
    auto consumers = mthread::thread_scope([&](mthread::task_scope& s) {
        for (int c = 0; c < 4; ++c) {
            s.run([&] {
                for (;;) {
                    auto item = handoff.get();
                    if (!item) {
                        break;
                    }
                    alloc.deallocate(*item);
                    freed.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }
    });
    EXPECT(consumers.has_value());
    EXPECT(producer.get().has_value());
    EXPECT_EQ(freed.load(), 64);

    // Multi-round same-thread refill after remote frees from worker threads.
    for (int round = 0; round < 4; ++round) {
        std::vector<void*> ptrs;
        ptrs.reserve(64);
        for (int i = 0; i < 64; ++i) {
            void* p = alloc.allocate(64);
            REQUIRE(static_cast<bool>(p));
            ptrs.push_back(p);
        }
        auto remote = mthread::spawn([&] {
            for (void* p : ptrs) {
                alloc.deallocate(p);
            }
        });
        EXPECT(remote.get().has_value());
    }
}

TEST("ebr_domain delays reclamation while pinned and supports nested pins") {
    auto dom_res = mthread::ebr_domain::create();
    REQUIRE(dom_res.has_value());
    auto dom = std::move(*dom_res);

    std::atomic<std::uint64_t> deleted{0};
    auto g1 = dom.pin();
    EXPECT(g1.is_pinned());
    {
        auto g2 = dom.pin();
        EXPECT(g2.is_pinned());
        dom.retire(new hp_node(1, &deleted), delete_hp_node);
        dom.try_reclaim();
        dom.try_reclaim();
        EXPECT_EQ(deleted.load(std::memory_order_acquire), std::uint64_t{0});
    }
    // Still pinned by outer guard g1.
    dom.try_reclaim();
    dom.try_reclaim();
    EXPECT_EQ(deleted.load(std::memory_order_acquire), std::uint64_t{0});

    g1.reset();
    EXPECT(!g1.is_pinned());

    for (int i = 0; i < 6; ++i) {
        dom.try_reclaim();
    }
    EXPECT_EQ(deleted.load(std::memory_order_acquire), std::uint64_t{1});
}

TEST("ebr_domain handles concurrent reader/writer ABA stress cleanly") {
    mthread::ebr_domain dom;
    std::atomic<hp_node*> current{new hp_node(1)};
    std::atomic<bool> stop{false};
    std::atomic<std::uint64_t> deleted{0};
    constexpr std::uint64_t k_updates = 400;

    auto reader_res = mthread::thread_scope([&](mthread::task_scope& s) {
        for (int r = 0; r < 3; ++r) {
            s.run([&] {
                while (!stop.load(std::memory_order_acquire)) {
                    auto g = dom.pin();
                    const hp_node* p = current.load(std::memory_order_acquire);
                    if (p != nullptr) {
                        volatile std::uint64_t observed = p->value;
                        MTHREAD_REQUIRE(observed >= 1 && observed <= k_updates + 1);
                    }
                }
            });
        }
        s.run([&] {
            for (std::uint64_t i = 2; i <= k_updates + 1; ++i) {
                auto* next = new hp_node(i, &deleted);
                hp_node* old = current.exchange(next, std::memory_order_acq_rel);
                old->deleted_counter = &deleted;
                dom.retire(old, delete_hp_node);
            }
            stop.store(true, std::memory_order_release);
        });
    });
    EXPECT(reader_res.has_value());

    hp_node* tail = current.exchange(nullptr, std::memory_order_acq_rel);
    if (tail != nullptr) {
        tail->deleted_counter = &deleted;
        dom.retire(tail, delete_hp_node);
    }
    for (int i = 0; i < 8; ++i) {
        dom.try_reclaim();
    }
    EXPECT_EQ(deleted.load(std::memory_order_acquire), k_updates + 1);
}

TEST("hazard_domain keeps protected nodes alive until guard resets") {
    auto dom_res = mthread::hazard_domain::create();
    REQUIRE(dom_res.has_value());
    auto dom = std::move(*dom_res);

    std::atomic<std::uint64_t> deleted{0};
    auto* n1 = new hp_node(42, &deleted);
    std::atomic<hp_node*> slot{n1};

    auto guard = dom.protect(slot);
    REQUIRE(static_cast<bool>(guard));
    EXPECT_EQ(guard->value, std::uint64_t{42});
    EXPECT_EQ((*guard).value, std::uint64_t{42});

    slot.store(nullptr, std::memory_order_release);
    dom.retire(n1, delete_hp_node);
    dom.reclaim();
    EXPECT_EQ(deleted.load(std::memory_order_acquire), std::uint64_t{0});

    // Empty slot yields empty guard.
    auto empty_guard = dom.protect(slot);
    EXPECT(!static_cast<bool>(empty_guard));

    guard.reset();
    dom.reclaim();
    EXPECT_EQ(deleted.load(std::memory_order_acquire), std::uint64_t{1});
}

TEST("hazard_domain handles concurrent protect/retire stress cleanly") {
    mthread::hazard_domain dom;
    std::atomic<hp_node*> current{new hp_node(1)};
    std::atomic<bool> stop{false};
    std::atomic<std::uint64_t> deleted{0};
    constexpr std::uint64_t k_updates = 300;

    auto res = mthread::thread_scope([&](mthread::task_scope& s) {
        for (int r = 0; r < 3; ++r) {
            s.run([&] {
                while (!stop.load(std::memory_order_acquire)) {
                    auto guard = dom.protect(current);
                    if (guard) {
                        volatile std::uint64_t observed = guard->value;
                        MTHREAD_REQUIRE(observed >= 1 && observed <= k_updates + 1);
                    }
                }
            });
        }
        s.run([&] {
            for (std::uint64_t i = 2; i <= k_updates + 1; ++i) {
                auto* next = new hp_node(i, &deleted);
                hp_node* old = current.exchange(next, std::memory_order_acq_rel);
                old->deleted_counter = &deleted;
                dom.retire(old, delete_hp_node);
            }
            stop.store(true, std::memory_order_release);
        });
    });
    EXPECT(res.has_value());

    hp_node* tail = current.exchange(nullptr, std::memory_order_acq_rel);
    if (tail != nullptr) {
        tail->deleted_counter = &deleted;
        dom.retire(tail, delete_hp_node);
    }
    dom.reclaim();
    EXPECT_EQ(deleted.load(std::memory_order_acquire), k_updates + 1);
}

TEST("short-lived slab and ebr domains prune TLS cache cleanly") {
    std::atomic<int> deleted{0};
    for (int i = 0; i < 64; ++i) {
        auto slab = mthread::slab_allocator::create(8).value();
        void* p = slab.allocate(64);
        REQUIRE((p != nullptr));
        slab.deallocate(p);

        auto ebr = mthread::ebr_domain::create().value();
        {
            auto pin = ebr.pin();
            EXPECT(pin.is_pinned());
            ebr.retire(new int(i), +[](int* v) noexcept { delete v; });
            ebr.retire(
                &deleted,
                +[](std::atomic<int>* d) noexcept { d->fetch_add(1, std::memory_order_relaxed); });
        }
        ebr.try_reclaim();
    }
    EXPECT_EQ(deleted.load(std::memory_order_relaxed), 64);
}

SUITE_END()

#else

SUITE_BEGIN("mthread.memory", "[memory]")

TEST("mthread.memory disabled") {
    EXPECT(true);
}

SUITE_END()

#endif
