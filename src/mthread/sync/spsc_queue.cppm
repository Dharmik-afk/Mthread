module;
#include <mthread/macros.hpp>

export module mthread.sync:spsc_queue;

import std;
import mthread.core;

namespace mthread::sync {

struct spsc_sync_state;

[[nodiscard]] MTHREAD_SYNC_API std::shared_ptr<spsc_sync_state>
make_spsc_sync_state(std::size_t requested_capacity);
[[nodiscard]] MTHREAD_SYNC_API std::size_t
spsc_ring_capacity(const spsc_sync_state& state) noexcept;
[[nodiscard]] MTHREAD_SYNC_API std::size_t spsc_capacity(const spsc_sync_state& state) noexcept;
[[nodiscard]] MTHREAD_SYNC_API std::size_t spsc_approx_size(const spsc_sync_state& state) noexcept;
[[nodiscard]] MTHREAD_SYNC_API bool spsc_is_closed(const spsc_sync_state& state) noexcept;
MTHREAD_SYNC_API void spsc_close(spsc_sync_state& state) noexcept;
[[nodiscard]] MTHREAD_SYNC_API result<void>
spsc_begin_push(spsc_sync_state& state, std::size_t& out_slot, std::size_t& out_head) noexcept;
MTHREAD_SYNC_API void spsc_commit_push(spsc_sync_state& state, std::size_t head) noexcept;
[[nodiscard]] MTHREAD_SYNC_API result<void> spsc_wait_push(spsc_sync_state& state, deadline d,
                                                           const stop_token& tok,
                                                           std::size_t& out_slot,
                                                           std::size_t& out_head);
[[nodiscard]] MTHREAD_SYNC_API result<void>
spsc_begin_pop(spsc_sync_state& state, std::size_t& out_slot, std::size_t& out_tail) noexcept;
MTHREAD_SYNC_API void spsc_commit_pop(spsc_sync_state& state, std::size_t tail) noexcept;
[[nodiscard]] MTHREAD_SYNC_API result<void> spsc_wait_pop(spsc_sync_state& state, deadline d,
                                                          const stop_token& tok,
                                                          std::size_t& out_slot,
                                                          std::size_t& out_tail);
MTHREAD_SYNC_API void spsc_drain_range(const spsc_sync_state& state, std::size_t& out_tail,
                                       std::size_t& out_head, std::size_t& out_mask) noexcept;

template <typename T> struct spsc_storage {
    struct alignas(T) slot_bytes {
        std::byte data[sizeof(T)];
    };

    std::shared_ptr<spsc_sync_state> sync_state;
    std::unique_ptr<slot_bytes[]> slots;

    explicit spsc_storage(std::size_t requested_capacity)
        : sync_state(make_spsc_sync_state(requested_capacity)),
          slots(std::make_unique<slot_bytes[]>(spsc_ring_capacity(*sync_state))) {}

    ~spsc_storage() noexcept {
        std::size_t tail = 0;
        std::size_t head = 0;
        std::size_t mask = 0;
        spsc_drain_range(*sync_state, tail, head, mask);
        for (std::size_t i = tail; i != head; ++i) {
            std::destroy_at(slot_ptr(i & mask));
        }
    }

    spsc_storage(const spsc_storage&) = delete;
    spsc_storage& operator=(const spsc_storage&) = delete;

    // Unconstructed storage pointer for placement-new (avoid std::launder before lifetime starts).
    [[nodiscard]] T* slot_raw(std::size_t slot) noexcept {
        return reinterpret_cast<T*>(slots[slot].data);
    }

    // Constructed object pointer for read/destroy.
    [[nodiscard]] T* slot_ptr(std::size_t slot) noexcept {
        return std::launder(reinterpret_cast<T*>(slots[slot].data));
    }
};

} // namespace mthread::sync

export namespace mthread {

template <typename T>
    requires std::move_constructible<T>
class spsc_queue;

template <typename T>
    requires std::move_constructible<T>
class spsc_sender {
public:
    inline ~spsc_sender() noexcept {
        if (storage_) {
            sync::spsc_close(*storage_->sync_state);
        }
    }

    spsc_sender(const spsc_sender&) = delete;
    spsc_sender& operator=(const spsc_sender&) = delete;

    inline spsc_sender(spsc_sender&&) noexcept = default;
    inline spsc_sender& operator=(spsc_sender&& other) noexcept {
        if (this != &other) {
            if (storage_) {
                sync::spsc_close(*storage_->sync_state);
            }
            storage_ = std::move(other.storage_);
        }
        return *this;
    }

    [[nodiscard]] inline result<void> put(T&& value, const stop_token& tok = {}) {
        return put_in(deadline::never(), std::move(value), tok);
    }

    [[nodiscard]] inline result<void> put(const T& value, const stop_token& tok = {})
        requires std::copy_constructible<T>
    {
        return put_in(deadline::never(), value, tok);
    }

    [[nodiscard]] inline result<void> put_in(deadline d, T&& value, const stop_token& tok = {}) {
        MTHREAD_REQUIRE(storage_ != nullptr);
        std::size_t slot = 0;
        std::size_t head = 0;
        auto r = sync::spsc_begin_push(*storage_->sync_state, slot, head);
        if (!r) {
            if (r.error() != errc::would_block) {
                return r;
            }
            r = sync::spsc_wait_push(*storage_->sync_state, d, tok, slot, head);
            if (!r) {
                return r;
            }
        }
        std::construct_at(storage_->slot_raw(slot), std::move(value));
        sync::spsc_commit_push(*storage_->sync_state, head);
        return ok();
    }

    [[nodiscard]] inline result<void> put_in(deadline d, const T& value, const stop_token& tok = {})
        requires std::copy_constructible<T>
    {
        MTHREAD_REQUIRE(storage_ != nullptr);
        std::size_t slot = 0;
        std::size_t head = 0;
        auto r = sync::spsc_begin_push(*storage_->sync_state, slot, head);
        if (!r) {
            if (r.error() != errc::would_block) {
                return r;
            }
            r = sync::spsc_wait_push(*storage_->sync_state, d, tok, slot, head);
            if (!r) {
                return r;
            }
        }
        std::construct_at(storage_->slot_raw(slot), value);
        sync::spsc_commit_push(*storage_->sync_state, head);
        return ok();
    }

    [[nodiscard]] inline result<void> try_put(T&& value) {
        MTHREAD_REQUIRE(storage_ != nullptr);
        std::size_t slot = 0;
        std::size_t head = 0;
        auto r = sync::spsc_begin_push(*storage_->sync_state, slot, head);
        if (!r) {
            return r;
        }
        std::construct_at(storage_->slot_raw(slot), std::move(value));
        sync::spsc_commit_push(*storage_->sync_state, head);
        return ok();
    }

    [[nodiscard]] inline result<void> try_put(const T& value)
        requires std::copy_constructible<T>
    {
        MTHREAD_REQUIRE(storage_ != nullptr);
        std::size_t slot = 0;
        std::size_t head = 0;
        auto r = sync::spsc_begin_push(*storage_->sync_state, slot, head);
        if (!r) {
            return r;
        }
        std::construct_at(storage_->slot_raw(slot), value);
        sync::spsc_commit_push(*storage_->sync_state, head);
        return ok();
    }

    inline void close() noexcept {
        MTHREAD_REQUIRE(storage_ != nullptr);
        sync::spsc_close(*storage_->sync_state);
    }

    [[nodiscard]] inline bool closed() const noexcept {
        MTHREAD_REQUIRE(storage_ != nullptr);
        return sync::spsc_is_closed(*storage_->sync_state);
    }

    [[nodiscard]] inline std::size_t capacity() const noexcept {
        MTHREAD_REQUIRE(storage_ != nullptr);
        return sync::spsc_capacity(*storage_->sync_state);
    }

    [[nodiscard]] inline std::size_t size() const noexcept {
        MTHREAD_REQUIRE(storage_ != nullptr);
        return sync::spsc_approx_size(*storage_->sync_state);
    }

private:
    friend class spsc_queue<T>;

    explicit inline spsc_sender(std::shared_ptr<sync::spsc_storage<T>> storage) noexcept
        : storage_(std::move(storage)) {}

    std::shared_ptr<sync::spsc_storage<T>> storage_;
};

template <typename T>
    requires std::move_constructible<T>
class spsc_receiver {
public:
    inline ~spsc_receiver() noexcept {
        if (storage_) {
            sync::spsc_close(*storage_->sync_state);
        }
    }

    spsc_receiver(const spsc_receiver&) = delete;
    spsc_receiver& operator=(const spsc_receiver&) = delete;

    inline spsc_receiver(spsc_receiver&&) noexcept = default;
    inline spsc_receiver& operator=(spsc_receiver&& other) noexcept {
        if (this != &other) {
            if (storage_) {
                sync::spsc_close(*storage_->sync_state);
            }
            storage_ = std::move(other.storage_);
        }
        return *this;
    }

    [[nodiscard]] inline result<T> get(const stop_token& tok = {}) {
        return get_in(deadline::never(), tok);
    }

    [[nodiscard]] inline result<T> get_in(deadline d, const stop_token& tok = {}) {
        MTHREAD_REQUIRE(storage_ != nullptr);
        std::size_t slot = 0;
        std::size_t tail = 0;
        auto r = sync::spsc_begin_pop(*storage_->sync_state, slot, tail);
        if (!r) {
            if (r.error() != errc::would_block) {
                return fail(r.error());
            }
            r = sync::spsc_wait_pop(*storage_->sync_state, d, tok, slot, tail);
            if (!r) {
                return fail(r.error());
            }
        }
        T* ptr = storage_->slot_ptr(slot);
        T out = std::move(*ptr);
        std::destroy_at(ptr);
        sync::spsc_commit_pop(*storage_->sync_state, tail);
        return ok(std::move(out));
    }

    [[nodiscard]] inline result<T> try_get() {
        MTHREAD_REQUIRE(storage_ != nullptr);
        std::size_t slot = 0;
        std::size_t tail = 0;
        auto r = sync::spsc_begin_pop(*storage_->sync_state, slot, tail);
        if (!r) {
            return fail(r.error());
        }
        T* ptr = storage_->slot_ptr(slot);
        T out = std::move(*ptr);
        std::destroy_at(ptr);
        sync::spsc_commit_pop(*storage_->sync_state, tail);
        return ok(std::move(out));
    }

    inline void close() noexcept {
        MTHREAD_REQUIRE(storage_ != nullptr);
        sync::spsc_close(*storage_->sync_state);
    }

    [[nodiscard]] inline bool closed() const noexcept {
        MTHREAD_REQUIRE(storage_ != nullptr);
        return sync::spsc_is_closed(*storage_->sync_state);
    }

    [[nodiscard]] inline std::size_t capacity() const noexcept {
        MTHREAD_REQUIRE(storage_ != nullptr);
        return sync::spsc_capacity(*storage_->sync_state);
    }

    [[nodiscard]] inline std::size_t size() const noexcept {
        MTHREAD_REQUIRE(storage_ != nullptr);
        return sync::spsc_approx_size(*storage_->sync_state);
    }

private:
    friend class spsc_queue<T>;

    explicit inline spsc_receiver(std::shared_ptr<sync::spsc_storage<T>> storage) noexcept
        : storage_(std::move(storage)) {}

    std::shared_ptr<sync::spsc_storage<T>> storage_;
};

template <typename T>
    requires std::move_constructible<T>
class spsc_queue {
public:
    [[nodiscard]] static inline result<std::pair<spsc_sender<T>, spsc_receiver<T>>>
    create(std::size_t capacity) {
        constexpr std::size_t max_capacity = (std::numeric_limits<std::size_t>::max() >> 1U) + 1U;
        if (capacity == 0 || capacity > max_capacity) {
            return fail(errc::invalid_argument);
        }
        auto storage = std::make_shared<sync::spsc_storage<T>>(capacity);
        return ok(std::pair<spsc_sender<T>, spsc_receiver<T>>{
            spsc_sender<T>{storage}, spsc_receiver<T>{std::move(storage)}});
    }
};

} // namespace mthread
