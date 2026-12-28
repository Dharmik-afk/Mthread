module;
#include <mthread/macros.hpp>

export module mthread.memory:hazard_ptr;

import std;
import mthread.core;

namespace mthread::memory {

struct hazard_state;
struct hp_slot;

[[nodiscard]] MTHREAD_MEMORY_API hp_slot* acquire_hp_slot(hazard_state& state) noexcept;
MTHREAD_MEMORY_API void store_hp_slot_and_fence(hp_slot* slot, void* ptr) noexcept;
MTHREAD_MEMORY_API void release_hp_slot(const std::shared_ptr<hazard_state>& state,
                                        hp_slot* slot) noexcept;
MTHREAD_MEMORY_API void retire_hp_node(hazard_state& state, void* guarded_ptr, void* node_ptr,
                                       void (*deleter)(void*) noexcept) noexcept;
MTHREAD_MEMORY_API void reclaim_hp_nodes(hazard_state& state) noexcept;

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
        : state_(std::move(other.state_)), slot_(std::exchange(other.slot_, nullptr)),
          ptr_(std::exchange(other.ptr_, nullptr)) {}

    inline hazard_guard& operator=(hazard_guard&& other) noexcept {
        if (this != &other) {
            reset();
            state_ = std::move(other.state_);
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
            ptr_ = nullptr;
            memory::release_hp_slot(state_, s);
            state_.reset();
        } else {
            ptr_ = nullptr;
        }
    }

private:
    friend class hazard_domain;

    inline hazard_guard(std::shared_ptr<memory::hazard_state> state, memory::hp_slot* slot,
                        T* ptr) noexcept
        : state_(std::move(state)), slot_(slot), ptr_(ptr) {}

    std::shared_ptr<memory::hazard_state> state_;
    memory::hp_slot* slot_{nullptr};
    T* ptr_{nullptr};
};

// Move-only bounded-memory Hazard Pointer domain (Michael 2004).
class hazard_domain {
public:
    MTHREAD_MEMORY_API hazard_domain();
    inline ~hazard_domain() noexcept = default;

    hazard_domain(const hazard_domain&) = delete;
    hazard_domain& operator=(const hazard_domain&) = delete;

    inline hazard_domain(hazard_domain&&) noexcept = default;
    inline hazard_domain& operator=(hazard_domain&&) noexcept = default;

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
                return hazard_guard<T>{state_, hp, p};
            }
            p = verify;
        }
        memory::release_hp_slot(state_, hp);
        return {};
    }

    template <typename T> void retire(T* ptr, void (*deleter)(T*) noexcept) noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        MTHREAD_REQUIRE(deleter != nullptr);
        if (ptr == nullptr) {
            return;
        }
        struct adapter {
            T* obj;
            void (*del)(T*) noexcept;
        };
        auto* box = new (std::nothrow) adapter{.obj = ptr, .del = deleter};
        if (box == nullptr) {
            deleter(ptr);
            return;
        }
        memory::retire_hp_node(*state_, static_cast<void*>(ptr), box, [](void* raw) noexcept {
            auto* b = static_cast<adapter*>(raw);
            b->del(b->obj);
            delete b;
        });
    }

    template <typename T> void retire(T* ptr) noexcept {
        retire<T>(ptr, [](T* p) noexcept { delete p; });
    }

    MTHREAD_MEMORY_API void reclaim() noexcept;

private:
    explicit inline hazard_domain(std::shared_ptr<memory::hazard_state> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<memory::hazard_state> state_;
};

} // namespace mthread
