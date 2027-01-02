module;
#include <mthread/macros.hpp>

module mthread.memory;

import std;

namespace mthread::memory {

namespace {

inline constexpr std::size_t k_ebr_reclaim_threshold = 32;

std::atomic<std::uint64_t> g_next_ebr_domain_id{1};

} // namespace

struct alignas(cache_line_size) ebr_slot {
    // Low bit: pinned (1) or unpinned (0). Upper bits: pinned epoch.
    std::atomic<std::uint64_t> epoch_and_pin{0};
    std::uint64_t pin_depth{0};
    bool claimed{false};
    ebr_retire_node* local_head{nullptr};
    std::size_t local_count{0};
    ebr_slot* next{nullptr};
};

struct ebr_state {
    // mthread-packed-atomics: control-block strong/weak refcounts share one cache line.
    std::atomic<std::size_t> strong{1};
    // +1 implicit weak reference held while strong > 0.
    std::atomic<std::size_t> weak{1};
    std::uint64_t domain_id;
    cache_aligned<std::atomic<std::uint64_t>> global_epoch{0};
    std::mutex slots_mtx;
    ebr_slot* slots_head{nullptr};
    std::mutex retired_mtx;
    ebr_retire_node* orphan_head{nullptr};

    ebr_state() noexcept
        : domain_id(g_next_ebr_domain_id.fetch_add(1, std::memory_order_relaxed)) {}

    ~ebr_state() noexcept {
        // Drain all remaining retired nodes on domain destruction.
        ebr_slot* slot = slots_head;
        slots_head = nullptr;
        while (slot != nullptr) {
            ebr_slot* next = slot->next;
            drain_list(slot->local_head);
            delete slot;
            slot = next;
        }
        drain_list(orphan_head);
        orphan_head = nullptr;
    }

    ebr_state(const ebr_state&) = delete;
    ebr_state& operator=(const ebr_state&) = delete;

    static void retain_weak(ebr_state* st) noexcept {
        st->weak.fetch_add(1, std::memory_order_relaxed);
    }

    static void release_weak(ebr_state* st) noexcept {
        if (st->weak.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete st;
        }
    }

    static void retain_strong(ebr_state* st) noexcept {
        st->strong.fetch_add(1, std::memory_order_relaxed);
    }

    static void release_strong(ebr_state* st) noexcept {
        if (st->strong.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            // Drain retired nodes synchronously when the last owner/guard dies, even if TLS caches
            // still hold a weak reference to this control block.
            st->drain_all_retired();
            release_weak(st);
        }
    }

    void drain_all_retired() noexcept {
        for (ebr_slot* slot = slots_head; slot != nullptr; slot = slot->next) {
            ebr_retire_node* local = std::exchange(slot->local_head, nullptr);
            slot->local_count = 0;
            drain_list(local);
        }
        ebr_retire_node* orphans = std::exchange(orphan_head, nullptr);
        drain_list(orphans);
    }

    static bool is_alive(const ebr_state* st) noexcept {
        return st->strong.load(std::memory_order_acquire) != 0;
    }

    static void drain_list(ebr_retire_node* head) noexcept {
        while (head != nullptr) {
            ebr_retire_node* next = head->next;
            // Node callback deletes the concrete derived node to avoid non-virtual base delete UB.
            if (head->run != nullptr) {
                head->run(head);
            }
            head = next;
        }
    }

    [[nodiscard]] ebr_slot* acquire_slot() noexcept {
        std::scoped_lock lk(slots_mtx);
        for (ebr_slot* slot = slots_head; slot != nullptr; slot = slot->next) {
            if (!slot->claimed) {
                slot->claimed = true;
                slot->pin_depth = 0;
                slot->epoch_and_pin.store(0, std::memory_order_release);
                return slot;
            }
        }
        auto* slot = new (std::nothrow) ebr_slot{};
        if (slot == nullptr) {
            return nullptr;
        }
        slot->claimed = true;
        slot->next = slots_head;
        slots_head = slot;
        return slot;
    }

    void release_slot(ebr_slot* slot) noexcept {
        if (slot == nullptr) {
            return;
        }
        ebr_retire_node* detached = nullptr;
        {
            std::scoped_lock lk(slots_mtx);
            slot->epoch_and_pin.store(0, std::memory_order_release);
            slot->pin_depth = 0;
            detached = std::exchange(slot->local_head, nullptr);
            slot->local_count = 0;
            slot->claimed = false;
        }
        if (detached != nullptr) {
            ebr_retire_node* tail = detached;
            while (tail->next != nullptr) {
                tail = tail->next;
            }
            std::scoped_lock rlk(retired_mtx);
            tail->next = orphan_head;
            orphan_head = detached;
        }
    }

    void try_advance_and_reclaim(ebr_slot* caller_slot) noexcept {
        std::uint64_t g = global_epoch.value.load(std::memory_order_acquire);
        bool can_advance = true;

        std::atomic_thread_fence(std::memory_order_seq_cst);
        {
            std::scoped_lock lk(slots_mtx);
            for (const ebr_slot* slot = slots_head; slot != nullptr; slot = slot->next) {
                const std::uint64_t val = slot->epoch_and_pin.load(std::memory_order_acquire);
                if ((val & 1ULL) != 0ULL && (val >> 1ULL) != g) {
                    can_advance = false;
                    break;
                }
            }
        }

        if (can_advance) {
            (void)global_epoch.value.compare_exchange_strong(g, g + 1, std::memory_order_acq_rel,
                                                             std::memory_order_acquire);
        }

        const std::uint64_t cur = global_epoch.value.load(std::memory_order_acquire);
        if (cur < 2) {
            return;
        }
        const std::uint64_t safe_epoch = cur - 2;
        ebr_retire_node* ready_head = nullptr;

        if (caller_slot != nullptr) {
            ebr_retire_node* keep_head = nullptr;
            std::size_t keep_count = 0;
            ebr_retire_node* node = std::exchange(caller_slot->local_head, nullptr);
            while (node != nullptr) {
                ebr_retire_node* next = node->next;
                if (node->retire_epoch <= safe_epoch) {
                    node->next = ready_head;
                    ready_head = node;
                } else {
                    node->next = keep_head;
                    keep_head = node;
                    ++keep_count;
                }
                node = next;
            }
            caller_slot->local_head = keep_head;
            caller_slot->local_count = keep_count;
        }

        {
            std::scoped_lock rlk(retired_mtx);
            ebr_retire_node* keep_head = nullptr;
            ebr_retire_node* node = std::exchange(orphan_head, nullptr);
            while (node != nullptr) {
                ebr_retire_node* next = node->next;
                if (node->retire_epoch <= safe_epoch) {
                    node->next = ready_head;
                    ready_head = node;
                } else {
                    node->next = keep_head;
                    keep_head = node;
                }
                node = next;
            }
            orphan_head = keep_head;
        }

        // Invoke user deleters strictly outside all internal locks.
        drain_list(ready_head);
    }
};

namespace {

struct tls_ebr_entry {
    std::uint64_t domain_id{0};
    ebr_state* state{nullptr};
    ebr_slot* slot{nullptr};
    tls_ebr_entry* next{nullptr};
};

struct tls_ebr_cache {
    tls_ebr_entry* head{nullptr};

    ~tls_ebr_cache() noexcept {
        tls_ebr_entry* cur = head;
        head = nullptr;
        while (cur != nullptr) {
            tls_ebr_entry* next = cur->next;
            if (cur->state != nullptr) {
                std::size_t s = cur->state->strong.load(std::memory_order_acquire);
                while (s != 0) {
                    if (cur->state->strong.compare_exchange_weak(
                            s, s + 1, std::memory_order_acq_rel, std::memory_order_acquire)) {
                        cur->state->release_slot(cur->slot);
                        ebr_state::release_strong(cur->state);
                        break;
                    }
                }
                ebr_state::release_weak(cur->state);
            }
            delete cur;
            cur = next;
        }
    }

    [[nodiscard]] ebr_slot* get_or_create(ebr_state* st) noexcept {
        const std::uint64_t id = st->domain_id;
        tls_ebr_entry** link = &head;
        while (*link != nullptr) {
            tls_ebr_entry* cur = *link;
            if (cur->state == nullptr || !ebr_state::is_alive(cur->state)) {
                *link = cur->next;
                if (cur->state != nullptr) {
                    ebr_state::release_weak(cur->state);
                }
                delete cur;
                continue;
            }
            if (cur->domain_id == id) {
                return cur->slot;
            }
            link = &cur->next;
        }
        ebr_slot* slot = st->acquire_slot();
        if (slot == nullptr) {
            return nullptr;
        }
        auto* entry = new (std::nothrow) tls_ebr_entry{
            .domain_id = id,
            .state = st,
            .slot = slot,
            .next = head,
        };
        if (entry == nullptr) {
            st->release_slot(slot);
            return nullptr;
        }
        ebr_state::retain_weak(st);
        head = entry;
        return slot;
    }

    [[nodiscard]] ebr_slot* find(std::uint64_t id) noexcept {
        tls_ebr_entry** link = &head;
        while (*link != nullptr) {
            tls_ebr_entry* cur = *link;
            if (cur->state == nullptr || !ebr_state::is_alive(cur->state)) {
                *link = cur->next;
                if (cur->state != nullptr) {
                    ebr_state::release_weak(cur->state);
                }
                delete cur;
                continue;
            }
            if (cur->domain_id == id) {
                return cur->slot;
            }
            link = &cur->next;
        }
        return nullptr;
    }
};

[[nodiscard]] tls_ebr_cache& thread_ebr_cache() noexcept {
    thread_local tls_ebr_cache cache;
    return cache;
}

} // namespace

void retain_ebr_state(ebr_state* state) noexcept {
    if (state != nullptr) {
        ebr_state::retain_strong(state);
    }
}

void release_ebr_state(ebr_state* state) noexcept {
    if (state != nullptr) {
        ebr_state::release_strong(state);
    }
}

void unpin_ebr_slot(ebr_slot* slot) noexcept {
    if (slot == nullptr) {
        return;
    }
    MTHREAD_REQUIRE(slot->pin_depth > 0);
    --slot->pin_depth;
    if (slot->pin_depth == 0) {
        slot->epoch_and_pin.store(0, std::memory_order_release);
    }
}

void reclaim_ebr_state(ebr_state& state) noexcept {
    ebr_slot* slot = thread_ebr_cache().find(state.domain_id);
    state.try_advance_and_reclaim(slot);
}

void enqueue_ebr_node(ebr_state& state, ebr_retire_node* node) noexcept {
    MTHREAD_REQUIRE(node != nullptr);
    node->retire_epoch = state.global_epoch.value.load(std::memory_order_acquire);

    ebr_slot* slot = thread_ebr_cache().find(state.domain_id);
    if (slot != nullptr) {
        node->next = slot->local_head;
        slot->local_head = node;
        ++slot->local_count;
        if (slot->local_count >= k_ebr_reclaim_threshold) {
            state.try_advance_and_reclaim(slot);
        }
        return;
    }

    {
        std::scoped_lock rlk(state.retired_mtx);
        node->next = state.orphan_head;
        state.orphan_head = node;
    }
    state.try_advance_and_reclaim(nullptr);
}

} // namespace mthread::memory

namespace mthread {

ebr_domain::ebr_domain() : state_(new memory::ebr_state()) {}

result<ebr_domain> ebr_domain::create() {
    auto* st = new (std::nothrow) memory::ebr_state();
    if (st == nullptr) {
        return fail(errc::resource_exhausted);
    }
    return ok(ebr_domain{st});
}

ebr_guard ebr_domain::pin() noexcept {
    MTHREAD_REQUIRE(state_ != nullptr);
    memory::ebr_slot* slot = memory::thread_ebr_cache().get_or_create(state_);
    MTHREAD_REQUIRE(slot != nullptr);

    if (slot->pin_depth == 0) {
        const std::uint64_t g = state_->global_epoch.value.load(std::memory_order_relaxed);
        slot->epoch_and_pin.store((g << 1ULL) | 1ULL, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        // Re-read epoch once in case an advance occurred concurrently with publication.
        const std::uint64_t confirmed = state_->global_epoch.value.load(std::memory_order_acquire);
        if (confirmed != g) {
            slot->epoch_and_pin.store((confirmed << 1ULL) | 1ULL, std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_seq_cst);
        }
    }
    ++slot->pin_depth;
    memory::retain_ebr_state(state_);
    return ebr_guard{state_, slot};
}

void ebr_domain::try_reclaim() noexcept {
    MTHREAD_REQUIRE(state_ != nullptr);
    memory::reclaim_ebr_state(*state_);
}

std::uint64_t ebr_domain::current_epoch() const noexcept {
    MTHREAD_REQUIRE(state_ != nullptr);
    return state_->global_epoch.value.load(std::memory_order_acquire);
}

} // namespace mthread
