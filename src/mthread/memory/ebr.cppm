module;
#include <mthread/macros.hpp>

export module mthread.memory:ebr;

import std;
import mthread.core;

namespace mthread::memory {

struct ebr_state;
struct ebr_slot;

MTHREAD_MEMORY_API void unpin_ebr_slot(ebr_slot* slot) noexcept;
MTHREAD_MEMORY_API void retire_ebr_node(ebr_state& state, void* ptr,
                                        void (*deleter)(void*) noexcept) noexcept;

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
        : state_(std::move(other.state_)), slot_(std::exchange(other.slot_, nullptr)) {}

    inline ebr_guard& operator=(ebr_guard&& other) noexcept {
        if (this != &other) {
            reset();
            state_ = std::move(other.state_);
            slot_ = std::exchange(other.slot_, nullptr);
        }
        return *this;
    }

    inline void reset() noexcept {
        if (slot_ != nullptr) {
            memory::ebr_slot* s = std::exchange(slot_, nullptr);
            memory::unpin_ebr_slot(s);
            state_.reset();
        }
    }

    [[nodiscard]] inline bool is_pinned() const noexcept { return slot_ != nullptr; }

private:
    friend class ebr_domain;

    inline ebr_guard(std::shared_ptr<memory::ebr_state> state, memory::ebr_slot* slot) noexcept
        : state_(std::move(state)), slot_(slot) {}

    std::shared_ptr<memory::ebr_state> state_;
    memory::ebr_slot* slot_{nullptr};
};

// Move-only Epoch-Based Reclamation domain using a 3-epoch protocol with monotonic epoch stamps.
class ebr_domain {
public:
    MTHREAD_MEMORY_API ebr_domain();
    inline ~ebr_domain() noexcept = default;

    ebr_domain(const ebr_domain&) = delete;
    ebr_domain& operator=(const ebr_domain&) = delete;

    inline ebr_domain(ebr_domain&&) noexcept = default;
    inline ebr_domain& operator=(ebr_domain&&) noexcept = default;

    [[nodiscard]] static MTHREAD_MEMORY_API result<ebr_domain> create();

    [[nodiscard]] MTHREAD_MEMORY_API ebr_guard pin() noexcept;

    template <typename T> void retire(T* ptr, void (*deleter)(T*) noexcept) noexcept {
        MTHREAD_REQUIRE(state_ != nullptr);
        MTHREAD_REQUIRE(deleter != nullptr);
        if (ptr == nullptr) {
            return;
        }
        // Trampoline keeps the implementation free of virtual tables and RTTI.
        struct adapter {
            T* obj;
            void (*del)(T*) noexcept;
        };
        auto* box = new (std::nothrow) adapter{.obj = ptr, .del = deleter};
        if (box == nullptr) {
            deleter(ptr);
            return;
        }
        memory::retire_ebr_node(*state_, box, [](void* raw) noexcept {
            auto* b = static_cast<adapter*>(raw);
            b->del(b->obj);
            delete b;
        });
    }

    template <typename T> void retire(T* ptr) noexcept {
        retire<T>(ptr, [](T* p) noexcept { delete p; });
    }

    MTHREAD_MEMORY_API void try_reclaim() noexcept;

    [[nodiscard]] MTHREAD_MEMORY_API std::uint64_t current_epoch() const noexcept;

private:
    explicit inline ebr_domain(std::shared_ptr<memory::ebr_state> state) noexcept
        : state_(std::move(state)) {}

    std::shared_ptr<memory::ebr_state> state_;
};

} // namespace mthread
