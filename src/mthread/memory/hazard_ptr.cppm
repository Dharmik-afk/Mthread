module;
#include <mthread/macros.hpp>

export module mthread.memory:hazard_ptr;

import std;
import mthread.core;

namespace mthread::memory {

struct hazard_state;
struct hp_slot;

struct hp_retire_node {
    void* guarded_ptr{nullptr};
    void (*run)(hp_retire_node*) noexcept {nullptr};
    hp_retire_node* next{nullptr};
};

MTHREAD_MEMORY_API void retain_hp_state(hazard_state* state) noexcept;
MTHREAD_MEMORY_API void release_hp_state(hazard_state* state) noexcept;
[[nodiscard]] MTHREAD_MEMORY_API hp_slot* acquire_hp_slot(hazard_state& state) noexcept;
MTHREAD_MEMORY_API void store_hp_slot_and_fence(hp_slot* slot, void* ptr) noexcept;
MTHREAD_MEMORY_API void release_hp_slot(hazard_state& state, hp_slot* slot) noexcept;
MTHREAD_MEMORY_API void enqueue_hp_node(hazard_state& state, hp_retire_node* node) noexcept;
MTHREAD_MEMORY_API void scan_hp_state(hazard_state& state) noexcept;

} // namespace mthread::memory

export namespace mthread {

class hazard_domain;

// Move-only RAII hazard-pointer protection guard.
template <typename T> class [[nodiscard]] hazard_guard {
public:
    inline hazard_guard() noexcept = default;
    inline ~hazard_guard() noexcept { reset(); }

    hazard_guard(const hazard_guard&) = delete;
    hazard_guard& operator=(const hazard_guard&) = delete;

    inline hazard_guard(hazard_guard&& other) noexcept
        : state_(std::exchange(other.state_, nullptr)), slot_(std::exchange(other.slot_, nullptr)),
          ptr_(std::exchange(other.ptr_, nullptr)) {}

    inline hazard_guard& operator=(hazard_guard&& other) noexcept {
        if (this != &other) {
            reset();
            state_ = std::exchange(other.state_, nullptr);
            slot_ = std::exchange(other.slot_, nullptr);
            ptr_ = std::exchange(other.ptr_, nullptr);
        }
        return *this;
    }

    [[nodiscard]] inline T* get() const noexcept { return ptr_; }
    [[nodiscard]] inline T* operator->() const noexcept {
        MTHREAD_REQUIRE(ptr_ != nullptr);
        return ptr_;
    }
    [[nodiscard]] inline T& operator*() const noexcept {
        MTHREAD_REQUIRE(ptr_ != nullptr);
        return *ptr_;
    }
    [[nodiscard]] explicit inline operator bool() const noexcept { return ptr_ != nullptr; }

    inline void reset() noexcept {
        if (slot_ != nullptr) {
            memory::hp_slot* s = std::exchange(slot_, nullptr);
            memory::hazard_state* st = std::exchange(state_, nullptr);
            ptr_ = nullptr;
            if (st != nullptr) {
                memory::release_hp_slot(*st, s);
                memory::release_hp_state(st);
            }
        } else {
            ptr_ = nullptr;
        }
    }

private:
    friend class hazard_domain;

    inline hazard_guard(memory::hazard_state* state, memory::hp_slot* slot, T* ptr) noexcept
        : state_(state), slot_(slot), ptr_(ptr) {}

    memory::hazard_state* state_{nullptr};
    memory::hp_slot* slot_{nullptr};
    T* ptr_{nullptr};
};

// Move-only bounded-memory Hazard Pointer domain (Michael 2004).
class hazard_domain {
public:
    MTHREAD_MEMORY_API hazard_domain();
    inline ~hazard_domain() noexcept {
        if (state_ != nullptr) {
            memory::release_hp_state(std::exchange(state_, nullptr));
        }
    }

    hazard_domain(const hazard_domain&) = delete;
    hazard_domain& operator=(const hazard_domain&) = delete;

    inline hazard_domain(hazard_domain&& other) noexcept
        : state_(std::exchange(other.state_, nullptr)) {}
    inline hazard_domain& operator=(hazard_domain&& other) noexcept {
        if (this != &other) {
            if (state_ != nullptr) {
                memory::release_hp_state(state_);
            }
            state_ = std::exchange(other.state_, nullptr);
        }
        return *this;
    }

    [[nodiscard]] static MTHREAD_MEMORY_API result<hazard_domain> create();

    template <typename T>
    [[nodiscard]] hazard_guard<T> protect(const std::atomic<T*>& slot) noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        memory::hp_slot* hp = memory::acquire_hp_slot(*state_);
        MTHREAD_REQUIRE(hp != nullptr);

        T* p = slot.load(std::memory_order_acquire);
        while (p != nullptr) {
            memory::store_hp_slot_and_fence(hp, static_cast<void*>(p));
            T* verify = slot.load(std::memory_order_acquire);
            if (verify == p) {
                memory::retain_hp_state(state_);
                return hazard_guard<T>{state_, hp, p};
            }
            p = verify;
        }
        memory::release_hp_slot(*state_, hp);
        return {};
    }

    template <typename T> void retire(T* ptr, void (*deleter)(T*) noexcept) noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        MTHREAD_REQUIRE(deleter != nullptr);
        if (ptr == nullptr) {
            return;
        }
        // Single-allocation non-virtual retire node (zero adapter box, zero RTTI).
        struct typed_node : memory::hp_retire_node {
            T* obj;
            void (*del)(T*) noexcept;
        };
        auto allocate_node = [&]() noexcept -> typed_node* {
            auto* n = new (std::nothrow) typed_node{};
            if (n != nullptr) {
                n->guarded_ptr = static_cast<void*>(ptr);
                n->run = [](memory::hp_retire_node* base) noexcept {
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
            memory::scan_hp_state(*state_);
            node = allocate_node();
            // Never call deleter(ptr) immediately while readers may hold a hazard_guard (UAF).
            MTHREAD_REQUIRE(node != nullptr);
        }
        memory::enqueue_hp_node(*state_, node);
    }

    template <typename T> void retire(T* ptr) noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        if (ptr == nullptr) {
            return;
        }
        struct default_node : memory::hp_retire_node {
            T* obj;
        };
        auto allocate_node = [&]() noexcept -> default_node* {
            auto* n = new (std::nothrow) default_node{};
            if (n != nullptr) {
                n->guarded_ptr = static_cast<void*>(ptr);
                n->run = [](memory::hp_retire_node* base) noexcept {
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
            memory::scan_hp_state(*state_);
            node = allocate_node();
            MTHREAD_REQUIRE(node != nullptr);
        }
        memory::enqueue_hp_node(*state_, node);
    }

    MTHREAD_MEMORY_API void reclaim() noexcept;

private:
    explicit inline hazard_domain(memory::hazard_state* state) noexcept : state_(state) {}

    memory::hazard_state* state_{nullptr};
};

} // namespace mthread
