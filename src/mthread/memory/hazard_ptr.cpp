module;
#include <mthread/macros.hpp>

module mthread.memory;

import std;

namespace mthread::memory {

namespace {

inline constexpr std::size_t k_hp_min_threshold = 32;

std::atomic<std::uint64_t> g_next_hp_domain_id{1};

struct hp_retire_node {
    void* guarded_ptr{nullptr};
    void* ptr{nullptr};
    void (*deleter)(void*) noexcept {nullptr};
    hp_retire_node* next{nullptr};
};

} // namespace

struct alignas(cache_line_size) hp_slot {
    std::atomic<void*> ptr{nullptr};
    bool in_use{false};
};

struct hazard_state {
    std::uint64_t domain_id;
    std::mutex slots_mtx;
    std::vector<std::unique_ptr<hp_slot>> slots;
    std::mutex retired_mtx;
    hp_retire_node* retired_head{nullptr};
    std::size_t retired_count{0};

    hazard_state() noexcept
        : domain_id(g_next_hp_domain_id.fetch_add(1, std::memory_order_relaxed)) {}

    ~hazard_state() noexcept {
        drain_list(retired_head);
        retired_head = nullptr;
        retired_count = 0;
    }

    hazard_state(const hazard_state&) = delete;
    hazard_state& operator=(const hazard_state&) = delete;

    static void drain_list(hp_retire_node* head) noexcept {
        while (head != nullptr) {
            hp_retire_node* next = head->next;
            if (head->deleter != nullptr) {
                head->deleter(head->ptr);
            }
            delete head;
            head = next;
        }
    }

    [[nodiscard]] hp_slot* acquire_slot() noexcept {
        std::scoped_lock lk(slots_mtx);
        for (auto& slot : slots) {
            if (slot && !slot->in_use) {
                slot->in_use = true;
                slot->ptr.store(nullptr, std::memory_order_release);
                return slot.get();
            }
        }
        auto slot = std::unique_ptr<hp_slot>(new (std::nothrow) hp_slot{});
        if (!slot) {
            return nullptr;
        }
        slot->in_use = true;
        hp_slot* raw = slot.get();
#if !MTHREAD_NO_EXCEPTIONS
        try {
            slots.push_back(std::move(slot));
        } catch (...) {
            return nullptr;
        }
#else
        slots.push_back(std::move(slot));
#endif
        return raw;
    }

    void release_slot(hp_slot* slot) noexcept {
        if (slot == nullptr) {
            return;
        }
        slot->ptr.store(nullptr, std::memory_order_release);
        std::scoped_lock lk(slots_mtx);
        slot->in_use = false;
    }

    [[nodiscard]] std::size_t slot_threshold() noexcept {
        std::scoped_lock lk(slots_mtx);
        return std::max<std::size_t>(k_hp_min_threshold, slots.size() * 2);
    }

    void scan_and_reclaim() noexcept {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        std::vector<void*> protected_ptrs;
        {
            std::scoped_lock lk(slots_mtx);
#if !MTHREAD_NO_EXCEPTIONS
            try {
                protected_ptrs.reserve(slots.size());
                for (const auto& slot : slots) {
                    if (!slot) {
                        continue;
                    }
                    void* p = slot->ptr.load(std::memory_order_acquire);
                    if (p != nullptr) {
                        protected_ptrs.push_back(p);
                    }
                }
            } catch (...) {
                return;
            }
#else
            protected_ptrs.reserve(slots.size());
            for (const auto& slot : slots) {
                if (!slot) {
                    continue;
                }
                void* p = slot->ptr.load(std::memory_order_acquire);
                if (p != nullptr) {
                    protected_ptrs.push_back(p);
                }
            }
#endif
        }
        std::ranges::sort(protected_ptrs);

        hp_retire_node* to_delete = nullptr;
        {
            std::scoped_lock rlk(retired_mtx);
            hp_retire_node* keep_head = nullptr;
            std::size_t keep_count = 0;
            hp_retire_node* node = std::exchange(retired_head, nullptr);
            while (node != nullptr) {
                hp_retire_node* next = node->next;
                if (std::ranges::binary_search(protected_ptrs, node->guarded_ptr)) {
                    node->next = keep_head;
                    keep_head = node;
                    ++keep_count;
                } else {
                    node->next = to_delete;
                    to_delete = node;
                }
                node = next;
            }
            retired_head = keep_head;
            retired_count = keep_count;
        }

        // Execute deleters outside all locks.
        drain_list(to_delete);
    }
};

hp_slot* acquire_hp_slot(hazard_state& state) noexcept {
    return state.acquire_slot();
}

void store_hp_slot_and_fence(hp_slot* slot, void* ptr) noexcept {
    MTHREAD_REQUIRE(slot != nullptr);
    slot->ptr.store(ptr, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_seq_cst);
}

void release_hp_slot(const std::shared_ptr<hazard_state>& state, hp_slot* slot) noexcept {
    if (state && slot != nullptr) {
        state->release_slot(slot);
    }
}

void retire_hp_node(hazard_state& state, void* guarded_ptr, void* node_ptr,
                    void (*deleter)(void*) noexcept) noexcept {
    auto* node = new (std::nothrow) hp_retire_node{
        .guarded_ptr = guarded_ptr,
        .ptr = node_ptr,
        .deleter = deleter,
        .next = nullptr,
    };
    if (node == nullptr) {
        MTHREAD_REQUIRE(false);
        return;
    }

    bool should_scan = false;
    {
        std::scoped_lock rlk(state.retired_mtx);
        node->next = state.retired_head;
        state.retired_head = node;
        ++state.retired_count;
        should_scan = state.retired_count >= k_hp_min_threshold;
    }
    if (should_scan) {
        std::size_t count = 0;
        {
            std::scoped_lock rlk(state.retired_mtx);
            count = state.retired_count;
        }
        if (count >= state.slot_threshold()) {
            state.scan_and_reclaim();
        }
    }
}

void reclaim_hp_nodes(hazard_state& state) noexcept {
    state.scan_and_reclaim();
}

} // namespace mthread::memory

namespace mthread {

hazard_domain::hazard_domain() : state_(std::make_shared<memory::hazard_state>()) {}

result<hazard_domain> hazard_domain::create() {
    auto st = std::shared_ptr<memory::hazard_state>(new (std::nothrow) memory::hazard_state());
    if (!st) {
        return fail(errc::resource_exhausted);
    }
    return ok(hazard_domain{std::move(st)});
}

void hazard_domain::reclaim() noexcept {
    MTHREAD_REQUIRE(state_ != nullptr);
    memory::reclaim_hp_nodes(*state_);
}

} // namespace mthread
