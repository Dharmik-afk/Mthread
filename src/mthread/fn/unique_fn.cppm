module;
#include <mthread/macros.hpp>

export module mthread.fn;

import std;

export namespace mthread::fn {

// Non-virtual, move-only, RTTI-safe type-erased callable with 48-byte inline SBO.
template <typename Sig> class unique_fn;

template <typename R, typename... Args> class unique_fn<R(Args...) noexcept> {
    static constexpr std::size_t inline_capacity = 48;
    static constexpr std::size_t inline_align = alignof(std::max_align_t);

    struct ops {
        R (*invoke)(void* storage, Args... args) noexcept;
        void (*move_to)(void* dst, void* src) noexcept;
        void (*destroy)(void* storage) noexcept;
    };

    template <typename Fn>
    static constexpr bool fits_inline =
        sizeof(Fn) <= inline_capacity && alignof(Fn) <= inline_align &&
        std::is_nothrow_move_constructible_v<Fn>;

    template <typename Fn> struct inline_vtable {
        static R invoke(void* storage, Args... args) noexcept {
            auto* fn = std::launder(static_cast<Fn*>(storage));
            if constexpr (std::is_void_v<R>) {
                (*fn)(std::forward<Args>(args)...);
            } else {
                return (*fn)(std::forward<Args>(args)...);
            }
        }

        static void move_to(void* dst, void* src) noexcept {
            auto* src_fn = std::launder(static_cast<Fn*>(src));
            std::construct_at(static_cast<Fn*>(dst), std::move(*src_fn));
            std::destroy_at(src_fn);
        }

        static void destroy(void* storage) noexcept {
            std::destroy_at(std::launder(static_cast<Fn*>(storage)));
        }

        static constexpr ops table{
            .invoke = &invoke,
            .move_to = &move_to,
            .destroy = &destroy,
        };
    };

    template <typename Fn> struct heap_vtable {
        static R invoke(void* storage, Args... args) noexcept {
            auto* fn = *std::launder(static_cast<Fn**>(storage));
            if constexpr (std::is_void_v<R>) {
                (*fn)(std::forward<Args>(args)...);
            } else {
                return (*fn)(std::forward<Args>(args)...);
            }
        }

        static void move_to(void* dst, void* src) noexcept {
            auto** src_slot = std::launder(static_cast<Fn**>(src));
            std::construct_at(static_cast<Fn**>(dst), std::exchange(*src_slot, nullptr));
        }

        static void destroy(void* storage) noexcept {
            auto** slot = std::launder(static_cast<Fn**>(storage));
            delete *slot;
            std::destroy_at(slot);
        }

        static constexpr ops table{
            .invoke = &invoke,
            .move_to = &move_to,
            .destroy = &destroy,
        };
    };

public:
    constexpr inline unique_fn() noexcept = default;
    constexpr inline unique_fn(std::nullptr_t) noexcept {}

    template <typename Fn>
        requires(!std::same_as<std::remove_cvref_t<Fn>, unique_fn>) &&
                (!std::same_as<std::remove_cvref_t<Fn>, std::nullptr_t>) &&
                std::constructible_from<std::decay_t<Fn>, Fn> &&
                std::is_nothrow_invocable_r_v<R, std::decay_t<Fn>&, Args...>
    explicit(false) unique_fn(Fn&& fn) {
        using decayed = std::decay_t<Fn>;
        if constexpr (std::is_pointer_v<decayed> || std::is_member_pointer_v<decayed>) {
            if (fn == nullptr) {
                return;
            }
        }
        if constexpr (fits_inline<decayed>) {
            std::construct_at(reinterpret_cast<decayed*>(storage_), std::forward<Fn>(fn));
            ops_ = &inline_vtable<decayed>::table;
        } else {
            auto* ptr = new decayed(std::forward<Fn>(fn));
            std::construct_at(reinterpret_cast<decayed**>(storage_), ptr);
            ops_ = &heap_vtable<decayed>::table;
        }
    }

    inline ~unique_fn() noexcept { reset(); }

    unique_fn(const unique_fn&) = delete;
    unique_fn& operator=(const unique_fn&) = delete;

    inline unique_fn(unique_fn&& other) noexcept : ops_(std::exchange(other.ops_, nullptr)) {
        if (ops_ != nullptr) {
            ops_->move_to(storage_, other.storage_);
        }
    }

    inline unique_fn& operator=(unique_fn&& other) noexcept {
        if (this != &other) {
            const ops* doomed_ops = std::exchange(ops_, nullptr);
            alignas(inline_align) std::byte doomed_storage[inline_capacity];
            if (doomed_ops != nullptr) {
                doomed_ops->move_to(doomed_storage, storage_);
            }
            ops_ = std::exchange(other.ops_, nullptr);
            if (ops_ != nullptr) {
                ops_->move_to(storage_, other.storage_);
            }
            if (doomed_ops != nullptr) {
                // Destroy previous callable after moving `other` in (safe if old payload owns it).
                doomed_ops->destroy(doomed_storage);
            }
        }
        return *this;
    }

    inline unique_fn& operator=(std::nullptr_t) noexcept {
        reset();
        return *this;
    }

    inline void reset() noexcept {
        if (ops_ != nullptr) {
            const ops* doomed_ops = std::exchange(ops_, nullptr);
            alignas(inline_align) std::byte doomed_storage[inline_capacity];
            doomed_ops->move_to(doomed_storage, storage_);
            doomed_ops->destroy(doomed_storage);
        }
    }

    [[nodiscard]] constexpr inline explicit operator bool() const noexcept {
        return ops_ != nullptr;
    }

    inline R operator()(Args... args) noexcept {
        MTHREAD_ASSERT(ops_ != nullptr);
        return ops_->invoke(storage_, std::forward<Args>(args)...);
    }

private:
    alignas(inline_align) std::byte storage_[inline_capacity]{};
    const ops* ops_{nullptr};
};

} // namespace mthread::fn

export namespace mthread::abi {

[[nodiscard]] MTHREAD_FN_API int fn_abi_version() noexcept;

} // namespace mthread::abi
