module;
#include <mthread/macros.hpp>

module mthread.memory;

import std;

namespace mthread::memory {

namespace {

inline constexpr std::size_t k_ebr_reclaim_threshold = 32;

std::atomic<std::uint64_t> g_next_ebr_domain_id{1};

struct ebr_retire_node {
    void* ptr{nullptr};
    void (*deleter)(void*) noexcept {nullptr};
    std::uint64_t retire_epoch{0};
    ebr_retire_node* next{nullptr};
};

} // namespace

struct alignas(cache_line_size) ebr_slot {
    // Low bit: pinned (1) or unpinned (0). Upper bits: pinned epoch.
    std::atomic<std::uint64_t> epoch_and_pin{0};
    std::uint64_t pin_depth{0};
    bool claimed{false};
    ebr_retire_node* local_head{nullptr};
    std::size_t local_count{0};
};

struct ebr_state {
    std::uint64_t domain_id;
    cache_aligned<std::atomic<std::uint64_t>> global_epoch{0};
    std::mutex slots_mtx;
    std::vector<std::unique_ptr<ebr_slot>> slots;
    std::mutex retired_mtx;
    ebr_retire_node* orphan_head{nullptr};

    ebr_state() noexcept
        : domain_id(g_next_ebr_domain_id.fetch_add(1, std::memory_order_relaxed)) {}

    ~ebr_state() noexcept {
        // Drain all remaining retired nodes on domain destruction.
        for (auto& slot : slots) {
            if (!slot) {
                continue;
            }
            drain_list(slot->local_head);
            slot->local_head = nullptr;
            slot->local_count = 0;
        }
        drain_list(orphan_head);
        orphan_head = nullptr;
    }

    ebr_state(const ebr_state&) = delete;
    ebr_state& operator=(const ebr_state&) = delete;

    static void drain_list(ebr_retire_node* head) noexcept {
        while (head != nullptr) {
            ebr_retire_node* next = head->next;
            if (head->deleter != nullptr) {
                head->deleter(head->ptr);
            }
            delete head;
            head = next;
        }
    }

    [[nodiscard]] ebr_slot* acquire_slot() noexcept {
        std::scoped_lock lk(slots_mtx);
        for (auto& slot : slots) {
            if (slot && !slot->claimed) {
                slot->claimed = true;
                slot->pin_depth = 0;
                slot->epoch_and_pin.store(0, std::memory_order_release);
                return slot.get();
            }
        }
        auto slot = std::unique_ptr<ebr_slot>(new (std::nothrow) ebr_slot{});
        if (!slot) {
            return nullptr;
        }
        slot->claimed = true;
        ebr_slot* raw = slot.get();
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
            for (const auto& slot : slots) {
                if (!slot) {
                    continue;
                }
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
    std::weak_ptr<ebr_state> state;
    ebr_slot* slot{nullptr};
};

struct tls_ebr_cache {
    std::vector<std::pair<std::uint64_t, tls_ebr_entry>> entries;

    ~tls_ebr_cache() noexcept {
        for (auto& [id, entry] : entries) {
            (void)id;
            if (auto st = entry.state.lock()) {
                st->release_slot(entry.slot);
            }
        }
        entries.clear();
    }

    [[nodiscard]] ebr_slot* get_or_create(const std::shared_ptr<ebr_state>& st) noexcept {
        const std::uint64_t id = st->domain_id;
        for (auto& [entry_id, entry] : entries) {
            if (entry_id == id) {
                if (!entry.state.expired()) {
                    return entry.slot;
                }
                entry.state = st;
                entry.slot = st->acquire_slot();
                return entry.slot;
            }
        }
        ebr_slot* slot = st->acquire_slot();
        if (slot == nullptr) {
            return nullptr;
        }
#if !MTHREAD_NO_EXCEPTIONS
        try {
            entries.emplace_back(id, tls_ebr_entry{.state = st, .slot = slot});
        } catch (...) {
            st->release_slot(slot);
            return nullptr;
        }
#else
        entries.emplace_back(id, tls_ebr_entry{.state = st, .slot = slot});
#endif
        return slot;
    }

    [[nodiscard]] ebr_slot* find(std::uint64_t id) noexcept {
        for (auto& [entry_id, entry] : entries) {
            if (entry_id == id && !entry.state.expired()) {
                return entry.slot;
            }
        }
        return nullptr;
    }
};

[[nodiscard]] tls_ebr_cache& thread_ebr_cache() noexcept {
    thread_local tls_ebr_cache cache;
    return cache;
}

} // namespace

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

void retire_ebr_node(ebr_state& state, void* ptr, void (*deleter)(void*) noexcept) noexcept {
    auto* node = new (std::nothrow) ebr_retire_node{
        .ptr = ptr,
        .deleter = deleter,
        .retire_epoch = state.global_epoch.value.load(std::memory_order_acquire),
        .next = nullptr,
    };
    if (node == nullptr) {
        // Fallback: unable to allocate tracking node, deferring would leak memory.
        MTHREAD_REQUIRE(false);
        return;
    }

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

ebr_domain::ebr_domain() : state_(std::make_shared<memory::ebr_state>()) {}

result<ebr_domain> ebr_domain::create() {
    auto st = std::shared_ptr<memory::ebr_state>(new (std::nothrow) memory::ebr_state());
    if (!st) {
        return fail(errc::resource_exhausted);
    }
    return ok(ebr_domain{std::move(st)});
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
    return ebr_guard{state_, slot};
}

void ebr_domain::try_reclaim() noexcept {
    MTHREAD_REQUIRE(state_ != nullptr);
    memory::ebr_slot* slot = memory::thread_ebr_cache().find(state_->domain_id);
    state_->try_advance_and_reclaim(slot);
}

std::uint64_t ebr_domain::current_epoch() const noexcept {
    MTHREAD_REQUIRE(state_ != nullptr);
    return state_->global_epoch.value.load(std::memory_order_acquire);
}

} // namespace mthread
