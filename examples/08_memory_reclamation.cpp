#include <mthread/macros.hpp>

import std;
import mthread;

#if MTHREAD_ENABLE_MEMORY

namespace {

struct reclaimed_node {
    std::uint64_t value{0};
    std::atomic<int>* freed_count{nullptr};
};

void delete_reclaimed_node(reclaimed_node* node) noexcept {
    if (node != nullptr) {
        if (node->freed_count != nullptr) {
            node->freed_count->fetch_add(1, std::memory_order_release);
        }
        delete node;
    }
}

} // namespace

// NOLINTNEXTLINE(bugprone-exception-escape) -- example reports errors via MTHREAD_REQUIRE
int main() {
    // 1. Slab allocator (64B-1024B classes) with cross-thread remote deallocation.
    auto slab = mthread::slab_allocator::create(16).value();
    MTHREAD_REQUIRE(slab.allocate(mthread::slab_allocator::max_size_class + 1) == nullptr);

    void* block = slab.allocate(64);
    MTHREAD_REQUIRE(block != nullptr);
    const std::uint64_t tag = 0xC0FFEE42ULL;
    std::memcpy(block, &tag, sizeof(tag));

    auto remote_free = mthread::spawn([&slab, block]() -> mthread::result<std::uint64_t> {
        std::uint64_t observed = 0;
        std::memcpy(&observed, block, sizeof(observed));
        slab.deallocate(block);
        return mthread::ok(observed);
    });
    const auto free_res = remote_free.get();
    MTHREAD_REQUIRE(free_res.has_value() && *free_res == tag);

    void* reused = slab.allocate(64);
    MTHREAD_REQUIRE(reused != nullptr);
    slab.deallocate(reused);

    // 2. Epoch-Based Reclamation (3-epoch protocol): pinned readers defer deletion.
    auto ebr = mthread::ebr_domain::create().value();
    std::atomic<int> ebr_freed{0};
    auto* ebr_node = new (std::nothrow) reclaimed_node{.value = 7, .freed_count = &ebr_freed};
    MTHREAD_REQUIRE(ebr_node != nullptr);
    {
        auto guard = ebr.pin();
        MTHREAD_REQUIRE(guard.is_pinned());
        ebr.retire(ebr_node, &delete_reclaimed_node);
        ebr.try_reclaim();
        MTHREAD_REQUIRE(ebr_freed.load(std::memory_order_acquire) == 0);
    }
    for (int i = 0; i < 4 && ebr_freed.load(std::memory_order_acquire) == 0; ++i) {
        ebr.try_reclaim();
    }
    MTHREAD_REQUIRE(ebr_freed.load(std::memory_order_acquire) == 1);

    // 3. Hazard pointers (Michael 2004): retired node stays alive until its guard resets.
    auto hp = mthread::hazard_domain::create().value();
    std::atomic<int> hp_freed{0};
    auto* hp_node = new (std::nothrow) reclaimed_node{.value = 42, .freed_count = &hp_freed};
    MTHREAD_REQUIRE(hp_node != nullptr);
    std::atomic<reclaimed_node*> slot{hp_node};

    auto hp_guard = hp.protect(slot);
    MTHREAD_REQUIRE(hp_guard && hp_guard->value == 42);
    slot.store(nullptr, std::memory_order_release);
    hp.retire(hp_node, &delete_reclaimed_node);
    hp.reclaim();
    MTHREAD_REQUIRE(hp_freed.load(std::memory_order_acquire) == 0);

    hp_guard.reset();
    hp.reclaim();
    MTHREAD_REQUIRE(hp_freed.load(std::memory_order_acquire) == 1);

    std::println("[08] slab=remote_free_ok ebr_freed={} hp_freed={}",
                 ebr_freed.load(std::memory_order_acquire),
                 hp_freed.load(std::memory_order_acquire));
    return 0;
}

#else

// NOLINTNEXTLINE(bugprone-exception-escape) -- example entry point
int main() {
    std::println("[08] mthread.memory disabled (MTHREAD_ENABLE_MEMORY=OFF)");
    return 0;
}

#endif
