module;
#include <mthread/macros.hpp>

module mthread.memory;

import std;

namespace mthread::memory {

namespace {

inline constexpr std::array<std::size_t, slab_allocator::size_class_count> k_class_sizes{
    64, 128, 256, 512, 1024,
};

inline constexpr std::uint32_t k_block_magic = 0x4D544842U; // "MTHB"

std::atomic<std::uint64_t> g_next_slab_domain_id{1};
std::atomic<std::uint64_t> g_next_slab_thread_token{1};

[[nodiscard]] std::uint64_t current_slab_thread_token() noexcept {
    thread_local const std::uint64_t token =
        g_next_slab_thread_token.fetch_add(1, std::memory_order_relaxed);
    return token;
}

[[nodiscard]] std::optional<std::size_t> class_index_for(std::size_t size) noexcept {
    for (std::size_t i = 0; i < k_class_sizes.size(); ++i) {
        if (size <= k_class_sizes[i]) {
            return i;
        }
    }
    return std::nullopt;
}

struct slab_arena;

struct alignas(std::max_align_t) block_header {
    slab_arena* arena{nullptr};
    block_header* next{nullptr};
    std::uint32_t class_idx{0};
    std::uint32_t magic{k_block_magic};
};

static_assert((sizeof(block_header) % alignof(std::max_align_t)) == 0);

struct slab_arena {
    std::uint64_t owner_token{0};
    std::array<block_header*, slab_allocator::size_class_count> local_free{};
    std::array<cache_aligned<std::atomic<block_header*>>, slab_allocator::size_class_count>
        remote_inbox{};
    std::vector<void*> chunks;
    std::atomic<bool> owner_active{true};

    explicit slab_arena(std::uint64_t token) noexcept : owner_token(token) {}

    slab_arena(const slab_arena&) = delete;
    slab_arena& operator=(const slab_arena&) = delete;
};

struct tls_slab_entry {
    std::weak_ptr<slab_state> state;
    slab_arena* arena{nullptr};
};

} // namespace

struct slab_state {
    std::uint64_t domain_id;
    std::size_t page_blocks;
    std::mutex arenas_mtx;
    std::vector<std::unique_ptr<slab_arena>> arenas;

    explicit slab_state(std::size_t blocks) noexcept
        : domain_id(g_next_slab_domain_id.fetch_add(1, std::memory_order_relaxed)),
          page_blocks(blocks) {}

    ~slab_state() noexcept {
        std::scoped_lock lk(arenas_mtx);
        for (auto& arena : arenas) {
            if (!arena) {
                continue;
            }
            for (void* chunk : arena->chunks) {
                ::operator delete(chunk);
            }
            arena->chunks.clear();
        }
        arenas.clear();
    }

    slab_state(const slab_state&) = delete;
    slab_state& operator=(const slab_state&) = delete;

    void mark_orphaned(slab_arena* arena) noexcept {
        if (arena != nullptr) {
            arena->owner_active.store(false, std::memory_order_release);
        }
    }

    [[nodiscard]] slab_arena* create_arena(std::uint64_t token) noexcept {
        std::scoped_lock lk(arenas_mtx);
        auto arena = std::unique_ptr<slab_arena>(new (std::nothrow) slab_arena(token));
        if (!arena) {
            return nullptr;
        }
        slab_arena* raw = arena.get();
#if !MTHREAD_NO_EXCEPTIONS
        try {
            arenas.push_back(std::move(arena));
        } catch (...) {
            return nullptr;
        }
#else
        arenas.push_back(std::move(arena));
#endif
        return raw;
    }

    [[nodiscard]] bool refill_local(slab_arena& arena, std::size_t cls) noexcept {
        // First drain lock-free remote MPSC frees into local_free.
        block_header* remote =
            arena.remote_inbox[cls].value.exchange(nullptr, std::memory_order_acquire);
        if (remote != nullptr) {
            arena.local_free[cls] = remote;
            return true;
        }

        const std::size_t block_bytes = sizeof(block_header) + k_class_sizes[cls];
        if (page_blocks > (std::numeric_limits<std::size_t>::max() / block_bytes)) {
            return false;
        }
        const std::size_t chunk_bytes = page_blocks * block_bytes;
        void* chunk = ::operator new(chunk_bytes, std::nothrow);
        if (chunk == nullptr) {
            return false;
        }

        {
            std::scoped_lock lk(arenas_mtx);
#if !MTHREAD_NO_EXCEPTIONS
            try {
                arena.chunks.push_back(chunk);
            } catch (...) {
                ::operator delete(chunk);
                return false;
            }
#else
            arena.chunks.push_back(chunk);
#endif
        }

        auto* base = static_cast<std::byte*>(chunk);
        block_header* head = nullptr;
        for (std::size_t i = page_blocks; i > 0; --i) {
            auto* slot = base + ((i - 1) * block_bytes);
            auto* hdr = new (slot) block_header{};
            hdr->arena = &arena;
            hdr->next = head;
            hdr->class_idx = static_cast<std::uint32_t>(cls);
            hdr->magic = k_block_magic;
            head = hdr;
        }
        arena.local_free[cls] = head;
        return true;
    }
};

namespace {

struct tls_slab_cache {
    std::vector<std::pair<std::uint64_t, tls_slab_entry>> entries;

    ~tls_slab_cache() noexcept {
        for (auto& [id, entry] : entries) {
            (void)id;
            if (auto st = entry.state.lock()) {
                st->mark_orphaned(entry.arena);
            }
        }
        entries.clear();
    }

    [[nodiscard]] slab_arena* get_or_create(const std::shared_ptr<slab_state>& st) noexcept {
        const std::uint64_t id = st->domain_id;
        for (auto& [entry_id, entry] : entries) {
            if (entry_id == id) {
                if (!entry.state.expired()) {
                    return entry.arena;
                }
                entry.state = st;
                entry.arena = st->create_arena(current_slab_thread_token());
                return entry.arena;
            }
        }

        slab_arena* arena = st->create_arena(current_slab_thread_token());
        if (arena == nullptr) {
            return nullptr;
        }
#if !MTHREAD_NO_EXCEPTIONS
        try {
            entries.emplace_back(id, tls_slab_entry{.state = st, .arena = arena});
        } catch (...) {
            st->mark_orphaned(arena);
            return nullptr;
        }
#else
        entries.emplace_back(id, tls_slab_entry{.state = st, .arena = arena});
#endif
        return arena;
    }
};

[[nodiscard]] tls_slab_cache& thread_slab_cache() noexcept {
    thread_local tls_slab_cache cache;
    return cache;
}

} // namespace

} // namespace mthread::memory

namespace mthread {

slab_allocator::slab_allocator(std::size_t blocks_per_page) {
    MTHREAD_REQUIRE(blocks_per_page > 0);
    state_ = std::make_shared<memory::slab_state>(blocks_per_page);
}

result<slab_allocator> slab_allocator::create(std::size_t blocks_per_page) {
    if (blocks_per_page == 0) {
        return fail(errc::invalid_argument);
    }
    auto st =
        std::shared_ptr<memory::slab_state>(new (std::nothrow) memory::slab_state(blocks_per_page));
    if (!st) {
        return fail(errc::resource_exhausted);
    }
    return ok(slab_allocator{std::move(st)});
}

void* slab_allocator::allocate(std::size_t size) noexcept {
    MTHREAD_REQUIRE(state_ != nullptr);
    const auto cls_opt = memory::class_index_for(size);
    if (!cls_opt) {
        return nullptr;
    }
    const std::size_t cls = *cls_opt;
    memory::slab_arena* arena = memory::thread_slab_cache().get_or_create(state_);
    if (arena == nullptr) {
        return nullptr;
    }
    if (arena->local_free[cls] == nullptr) {
        if (!state_->refill_local(*arena, cls)) {
            return nullptr;
        }
    }
    memory::block_header* hdr = arena->local_free[cls];
    arena->local_free[cls] = hdr->next;
    hdr->next = nullptr;
    return static_cast<void*>(hdr + 1);
}

void slab_allocator::deallocate(void* ptr) noexcept {
    MTHREAD_REQUIRE(state_ != nullptr);
    if (ptr == nullptr) {
        return;
    }
    auto* hdr = static_cast<memory::block_header*>(ptr) - 1;
    MTHREAD_REQUIRE(hdr->magic == memory::k_block_magic);
    MTHREAD_REQUIRE(hdr->arena != nullptr);
    MTHREAD_REQUIRE(hdr->class_idx < size_class_count);

    memory::slab_arena* arena = hdr->arena;
    const std::size_t cls = hdr->class_idx;
    if (arena->owner_token == memory::current_slab_thread_token() &&
        arena->owner_active.load(std::memory_order_acquire)) {
        hdr->next = arena->local_free[cls];
        arena->local_free[cls] = hdr;
        return;
    }

    // Lock-free MPSC Treiber push onto the owning arena's remote inbox.
    auto& inbox = arena->remote_inbox[cls].value;
    memory::block_header* head = inbox.load(std::memory_order_relaxed);
    do {
        hdr->next = head;
    } while (!inbox.compare_exchange_weak(head, hdr, std::memory_order_release,
                                          std::memory_order_relaxed));
}

std::size_t slab_allocator::blocks_per_page() const noexcept {
    MTHREAD_REQUIRE(state_ != nullptr);
    return state_->page_blocks;
}

} // namespace mthread
