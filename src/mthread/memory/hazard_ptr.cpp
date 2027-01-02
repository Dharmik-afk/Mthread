module;
#include <mthread/macros.hpp>

module mthread.memory;

import std;

namespace mthread::memory {

namespace {

inline constexpr std::size_t k_hp_min_threshold = 32;
inline constexpr std::size_t k_hp_inline_scan_cap = 64;

} // namespace

struct alignas(cache_line_size) hp_slot {
    std::atomic<void*> ptr{nullptr};
    bool in_use{false};
    hp_slot* next{nullptr};
};

struct hazard_state {
    alignas(cache_line_size) std::atomic<std::size_t> refs{1};
    alignas(cache_line_size) std::mutex slots_mtx;
    hp_slot* slots_head{nullptr};
    std::size_t slot_count{0};
    alignas(cache_line_size) std::mutex retired_mtx;
    hp_retire_node* retired_head{nullptr};
    std::size_t retired_count{0};

    hazard_state() noexcept = default;

    ~hazard_state() noexcept {
        drain_list(retired_head);
        retired_head = nullptr;
        retired_count = 0;
        hp_slot* slot = slots_head;
        slots_head = nullptr;
        while (slot != nullptr) {
            hp_slot* next = slot->next;
            delete slot;
            slot = next;
        }
    }

    hazard_state(const hazard_state&) = delete;
    hazard_state& operator=(const hazard_state&) = delete;

    static void retain(hazard_state* st) noexcept {
        st->refs.fetch_add(1, std::memory_order_relaxed);
    }

    static void release(hazard_state* st) noexcept {
        if (st->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete st;
        }
    }

    static void drain_list(hp_retire_node* head) noexcept {
        while (head != nullptr) {
            hp_retire_node* next = head->next;
            // Node callback deletes the concrete derived node to avoid non-virtual base delete UB.
            if (head->run != nullptr) {
                head->run(head);
            }
            head = next;
        }
    }

    [[nodiscard]] hp_slot* acquire_slot() noexcept {
        std::scoped_lock lk(slots_mtx);
        for (hp_slot* slot = slots_head; slot != nullptr; slot = slot->next) {
            if (!slot->in_use) {
                slot->in_use = true;
                slot->ptr.store(nullptr, std::memory_order_release);
                return slot;
            }
        }
        auto* slot = new (std::nothrow) hp_slot{};
        if (slot == nullptr) {
            return nullptr;
        }
        slot->in_use = true;
        slot->next = slots_head;
        slots_head = slot;
        ++slot_count;
        return slot;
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
        return std::max<std::size_t>(k_hp_min_threshold, slot_count * 2);
    }

    void scan_and_reclaim() noexcept {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        std::array<void*, k_hp_inline_scan_cap> inline_buf{};
        std::unique_ptr<void*[]> heap_buf;
        void** protected_data = inline_buf.data();
        std::size_t protected_count = 0;

        {
            std::scoped_lock lk(slots_mtx);
            if (slot_count > k_hp_inline_scan_cap) {
                heap_buf.reset(new (std::nothrow) void*[slot_count]);
                if (!heap_buf) {
                    return;
                }
                protected_data = heap_buf.get();
            }
            for (const hp_slot* slot = slots_head; slot != nullptr; slot = slot->next) {
                void* p = slot->ptr.load(std::memory_order_acquire);
                if (p != nullptr) {
                    protected_data[protected_count++] = p;
                }
            }
        }
        std::span<void*> protected_span{protected_data, protected_count};
        std::ranges::sort(protected_span);

        hp_retire_node* to_delete = nullptr;
        {
            std::scoped_lock rlk(retired_mtx);
            hp_retire_node* keep_head = nullptr;
            std::size_t keep_count = 0;
            hp_retire_node* node = std::exchange(retired_head, nullptr);
            while (node != nullptr) {
                hp_retire_node* next = node->next;
                if (std::ranges::binary_search(protected_span, node->guarded_ptr)) {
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

void retain_hp_state(hazard_state* state) noexcept {
    if (state != nullptr) {
        hazard_state::retain(state);
    }
}

void release_hp_state(hazard_state* state) noexcept {
    if (state != nullptr) {
        hazard_state::release(state);
    }
}

hp_slot* acquire_hp_slot(hazard_state& state) noexcept {
    return state.acquire_slot();
}

void store_hp_slot_and_fence(hp_slot* slot, void* ptr) noexcept {
    MTHREAD_REQUIRE(slot != nullptr);
    slot->ptr.store(ptr, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_seq_cst);
}

void release_hp_slot(hazard_state& state, hp_slot* slot) noexcept {
    state.release_slot(slot);
}

void enqueue_hp_node(hazard_state& state, hp_retire_node* node) noexcept {
    MTHREAD_REQUIRE(node != nullptr);
    std::size_t count = 0;
    {
        std::scoped_lock rlk(state.retired_mtx);
        node->next = state.retired_head;
        state.retired_head = node;
        count = ++state.retired_count;
    }
    if (count >= k_hp_min_threshold && count >= state.slot_threshold()) {
        state.scan_and_reclaim();
    }
}

void scan_hp_state(hazard_state& state) noexcept {
    state.scan_and_reclaim();
}

} // namespace mthread::memory

namespace mthread {

hazard_domain::hazard_domain() : state_(new memory::hazard_state()) {}

result<hazard_domain> hazard_domain::create() {
    auto* st = new (std::nothrow) memory::hazard_state();
    if (st == nullptr) {
        return fail(errc::resource_exhausted);
    }
    return ok(hazard_domain{st});
}

void hazard_domain::reclaim() noexcept {
    MTHREAD_REQUIRE(state_ != nullptr);
    state_->scan_and_reclaim();
}

} // namespace mthread
