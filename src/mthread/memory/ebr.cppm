module;
#include <mthread/macros.hpp>

export module mthread.memory:ebr;

import std;
import mthread.core;

namespace mthread::memory {

struct ebr_state;
struct ebr_slot;

struct ebr_retire_node {
    void (*run)(ebr_retire_node*) noexcept {nullptr};
    std::uint64_t retire_epoch{0};
    ebr_retire_node* next{nullptr};
};

MTHREAD_MEMORY_API void retain_ebr_state(ebr_state* state) noexcept;
MTHREAD_MEMORY_API void release_ebr_state(ebr_state* state) noexcept;
MTHREAD_MEMORY_API void unpin_ebr_slot(ebr_slot* slot) noexcept;
MTHREAD_MEMORY_API void reclaim_ebr_state(ebr_state& state) noexcept;
MTHREAD_MEMORY_API void enqueue_ebr_node(ebr_state& state, ebr_retire_node* node) noexcept;

} // namespace mthread::memory

export namespace mthread {

class ebr_domain;

// Movable RAII epoch pin guard. Keeping an `ebr_guard` alive prevents reclamation of any node
// retired during or after the pinned epoch.
class [[nodiscard]] ebr_guard {
public:
    inline ebr_guard() noexcept = default;
    inline ~ebr_guard() noexcept { reset(); }

    ebr_guard(const ebr_guard&) = delete;
    ebr_guard& operator=(const ebr_guard&) = delete;

    inline ebr_guard(ebr_guard&& other) noexcept
        : state_(std::exchange(other.state_, nullptr)), slot_(std::exchange(other.slot_, nullptr))
#if !defined(NDEBUG)
          ,
          owner_thread_(std::exchange(other.owner_thread_, std::thread::id{}))
#endif
    {
    }

    inline ebr_guard& operator=(ebr_guard&& other) noexcept {
        if (this != &other) {
            reset();
            state_ = std::exchange(other.state_, nullptr);
            slot_ = std::exchange(other.slot_, nullptr);
#if !defined(NDEBUG)
            owner_thread_ = std::exchange(other.owner_thread_, std::thread::id{});
#endif
        }
        return *this;
    }

    inline void reset() noexcept {
        if (slot_ != nullptr) {
#if !defined(NDEBUG)
            MTHREAD_ASSERT(owner_thread_ == std::this_thread::get_id());
            owner_thread_ = {};
#endif
            memory::ebr_slot* s = std::exchange(slot_, nullptr);
            memory::ebr_state* st = std::exchange(state_, nullptr);
            memory::unpin_ebr_slot(s);
            if (st != nullptr) {
                memory::release_ebr_state(st);
            }
        }
    }

    [[nodiscard]] inline bool is_pinned() const noexcept { return slot_ != nullptr; }

private:
    friend class ebr_domain;

    inline ebr_guard(memory::ebr_state* state, memory::ebr_slot* slot) noexcept
        : state_(state), slot_(slot)
#if !defined(NDEBUG)
          ,
          owner_thread_(std::this_thread::get_id())
#endif
    {
    }

    memory::ebr_state* state_{nullptr};
    memory::ebr_slot* slot_{nullptr};
#if !defined(NDEBUG)
    std::thread::id owner_thread_{};
#endif
};

// Move-only Epoch-Based Reclamation domain using a 3-epoch protocol with monotonic epoch stamps.
class ebr_domain {
public:
    MTHREAD_MEMORY_API ebr_domain();
    inline ~ebr_domain() noexcept {
        if (state_ != nullptr) {
            memory::release_ebr_state(std::exchange(state_, nullptr));
        }
    }

    ebr_domain(const ebr_domain&) = delete;
    ebr_domain& operator=(const ebr_domain&) = delete;

    inline ebr_domain(ebr_domain&& other) noexcept : state_(std::exchange(other.state_, nullptr)) {}
    inline ebr_domain& operator=(ebr_domain&& other) noexcept {
        if (this != &other) {
            if (state_ != nullptr) {
                memory::release_ebr_state(state_);
            }
            state_ = std::exchange(other.state_, nullptr);
        }
        return *this;
    }

    [[nodiscard]] static MTHREAD_MEMORY_API result<ebr_domain> create();

    [[nodiscard]] MTHREAD_MEMORY_API ebr_guard pin() noexcept;

    template <typename T> void retire(T* ptr, void (*deleter)(T*) noexcept) noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        MTHREAD_REQUIRE(deleter != nullptr);
        if (ptr == nullptr) {
            return;
        }
        // Single-allocation non-virtual retire node (zero adapter box, zero RTTI).
        struct typed_node : memory::ebr_retire_node {
            T* obj;
            void (*del)(T*) noexcept;
        };
        auto allocate_node = [&]() noexcept -> typed_node* {
            auto* n = new (std::nothrow) typed_node{};
            if (n != nullptr) {
                n->run = [](memory::ebr_retire_node* base) noexcept {
                    auto* tn = static_cast<typed_node*>(base);
                    T* obj = tn->obj;
                    auto del = tn->del;
                    delete tn;
                    del(obj);
                };
                n->obj = ptr;
                n->del = deleter;
            }
            return n;
        };
        typed_node* node = allocate_node();
        if (node == nullptr) {
            memory::reclaim_ebr_state(*state_);
            node = allocate_node();
            // Never call deleter(ptr) immediately while readers may still be pinned (UAF).
            MTHREAD_REQUIRE(node != nullptr);
        }
        memory::enqueue_ebr_node(*state_, node);
    }

    template <typename T> void retire(T* ptr) noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (ptr == nullptr) {
            return;
        }
        struct default_node : memory::ebr_retire_node {
            T* obj;
        };
        auto allocate_node = [&]() noexcept -> default_node* {
            auto* n = new (std::nothrow) default_node{};
            if (n != nullptr) {
                n->run = [](memory::ebr_retire_node* base) noexcept {
                    auto* dn = static_cast<default_node*>(base);
                    T* obj = dn->obj;
                    delete dn;
                    delete obj;
                };
                n->obj = ptr;
            }
            return n;
        };
        default_node* node = allocate_node();
        if (node == nullptr) {
            memory::reclaim_ebr_state(*state_);
            node = allocate_node();
            MTHREAD_REQUIRE(node != nullptr);
        }
        memory::enqueue_ebr_node(*state_, node);
    }

    MTHREAD_MEMORY_API void try_reclaim() noexcept;

    [[nodiscard]] MTHREAD_MEMORY_API std::uint64_t current_epoch() const noexcept;

private:
    explicit inline ebr_domain(memory::ebr_state* state) noexcept : state_(state) {}

    memory::ebr_state* state_{nullptr};
};

} // namespace mthread
