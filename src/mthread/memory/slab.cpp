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

struct slab_chunk {
    void* raw{nullptr};
    slab_chunk* next{nullptr};
};

struct slab_arena {
    std::uint64_t owner_token{0};
    std::array<block_header*, slab_allocator::size_class_count> local_free{};
    std::array<cache_aligned<std::atomic<block_header*>>, slab_allocator::size_class_count>
        remote_inbox{};
    slab_chunk* chunks_head{nullptr};
    slab_arena* next{nullptr};
    std::atomic<bool> owner_active{true};

    explicit slab_arena(std::uint64_t token) noexcept : owner_token(token) {}

    slab_arena(const slab_arena&) = delete;
    slab_arena& operator=(const slab_arena&) = delete;
};

struct tls_slab_entry {
    std::uint64_t domain_id{0};
    slab_state* state{nullptr};
    slab_arena* arena{nullptr};
    tls_slab_entry* next{nullptr};
};

} // namespace

struct slab_state {
    // mthread-packed-atomics: control-block strong/weak refcounts share one cache line.
    std::atomic<std::size_t> strong{1};
    // +1 implicit weak reference held while strong > 0.
    std::atomic<std::size_t> weak{1};
    std::uint64_t domain_id;
    std::size_t page_blocks;
    std::mutex arenas_mtx;
    slab_arena* arenas_head{nullptr};

    explicit slab_state(std::size_t blocks) noexcept
        : domain_id(g_next_slab_domain_id.fetch_add(1, std::memory_order_relaxed)),
          page_blocks(blocks) {}

    ~slab_state() noexcept {
        slab_arena* arena = arenas_head;
        arenas_head = nullptr;
        while (arena != nullptr) {
            slab_arena* next_arena = arena->next;
            slab_chunk* chunk = arena->chunks_head;
            while (chunk != nullptr) {
                slab_chunk* next_chunk = chunk->next;
                ::operator delete(chunk->raw);
                delete chunk;
                chunk = next_chunk;
            }
            delete arena;
            arena = next_arena;
        }
    }

    slab_state(const slab_state&) = delete;
    slab_state& operator=(const slab_state&) = delete;

    static void retain_weak(slab_state* st) noexcept {
        st->weak.fetch_add(1, std::memory_order_relaxed);
    }

    static void release_weak(slab_state* st) noexcept {
        if (st->weak.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete st;
        }
    }

    static void retain_strong(slab_state* st) noexcept {
        st->strong.fetch_add(1, std::memory_order_relaxed);
    }

    static void release_strong(slab_state* st) noexcept {
        if (st->strong.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            release_weak(st);
        }
    }

    static bool is_alive(const slab_state* st) noexcept {
        return st->strong.load(std::memory_order_acquire) != 0;
    }

    void mark_orphaned(slab_arena* arena) noexcept {
        if (arena != nullptr) {
            arena->owner_active.store(false, std::memory_order_release);
        }
    }

    [[nodiscard]] slab_arena* create_arena(std::uint64_t token) noexcept {
        auto* arena = new (std::nothrow) slab_arena(token);
        if (arena == nullptr) {
            return nullptr;
        }
        std::scoped_lock lk(arenas_mtx);
        arena->next = arenas_head;
        arenas_head = arena;
        return arena;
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
        auto* node = new (std::nothrow) slab_chunk{.raw = chunk, .next = nullptr};
        if (node == nullptr) {
            ::operator delete(chunk);
            return false;
        }

        {
            std::scoped_lock lk(arenas_mtx);
            node->next = arena.chunks_head;
            arena.chunks_head = node;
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
    tls_slab_entry* head{nullptr};

    ~tls_slab_cache() noexcept {
        tls_slab_entry* cur = head;
        head = nullptr;
        while (cur != nullptr) {
            tls_slab_entry* next = cur->next;
            if (cur->state != nullptr) {
                if (slab_state::is_alive(cur->state)) {
                    // Protect against concurrent drop with a strong retain while marking orphaned.
                    std::size_t s = cur->state->strong.load(std::memory_order_acquire);
                    while (s != 0) {
                        if (cur->state->strong.compare_exchange_weak(
                                s, s + 1, std::memory_order_acq_rel, std::memory_order_acquire)) {
                            cur->state->mark_orphaned(cur->arena);
                            slab_state::release_strong(cur->state);
                            break;
                        }
                    }
                }
                slab_state::release_weak(cur->state);
            }
            delete cur;
            cur = next;
        }
    }

    [[nodiscard]] slab_arena* get_or_create(slab_state* st) noexcept {
        const std::uint64_t id = st->domain_id;
        tls_slab_entry** link = &head;
        while (*link != nullptr) {
            tls_slab_entry* cur = *link;
            if (cur->state == nullptr || !slab_state::is_alive(cur->state)) {
                *link = cur->next;
                if (cur->state != nullptr) {
                    slab_state::release_weak(cur->state);
                }
                delete cur;
                continue;
            }
            if (cur->domain_id == id) {
                return cur->arena;
            }
            link = &cur->next;
        }

        slab_arena* arena = st->create_arena(current_slab_thread_token());
        if (arena == nullptr) {
            return nullptr;
        }
        auto* entry = new (std::nothrow) tls_slab_entry{
            .domain_id = id,
            .state = st,
            .arena = arena,
            .next = head,
        };
        if (entry == nullptr) {
            st->mark_orphaned(arena);
            return nullptr;
        }
        slab_state::retain_weak(st);
        head = entry;
        return arena;
    }
};

[[nodiscard]] tls_slab_cache& thread_slab_cache() noexcept {
    thread_local tls_slab_cache cache;
    return cache;
}

} // namespace

void retain_slab_state(slab_state* state) noexcept {
    if (state != nullptr) {
        slab_state::retain_strong(state);
    }
}

void release_slab_state(slab_state* state) noexcept {
    if (state != nullptr) {
        slab_state::release_strong(state);
    }
}

} // namespace mthread::memory

namespace mthread {

slab_allocator::slab_allocator(std::size_t blocks_per_page) {
    MTHREAD_REQUIRE(blocks_per_page > 0);
    state_ = new memory::slab_state(blocks_per_page);
}

result<slab_allocator> slab_allocator::create(std::size_t blocks_per_page) {
    if (blocks_per_page == 0) {
        return fail(errc::invalid_argument);
    }
    auto* st = new (std::nothrow) memory::slab_state(blocks_per_page);
    if (st == nullptr) {
        return fail(errc::resource_exhausted);
    }
    return ok(slab_allocator{st});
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
