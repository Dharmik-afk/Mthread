#ifndef MTHREAD_SYNC_SPSC_RING_HPP
#define MTHREAD_SYNC_SPSC_RING_HPP

// Shared lock-free SPSC ring-buffer index state machine.
// Compiled by both mthread.sync (via sync.cpp GMF) and GenMC litmus tests
// (-DMTHREAD_MODEL_CHECK=1) so verified acquire/release ordering matches production code.

#include <atomic>
#include <cstddef>

#ifndef MTHREAD_SYNC_CACHE_LINE_SIZE
#if defined(__APPLE__) && defined(__aarch64__)
#define MTHREAD_SYNC_CACHE_LINE_SIZE 128
#else
#define MTHREAD_SYNC_CACHE_LINE_SIZE 64
#endif
#endif

namespace mthread::sync {

inline std::size_t spsc_next_pow2(std::size_t n) noexcept {
    if (n <= 1) {
        return 1;
    }
    std::size_t p = 1;
    while (p < n && p <= (static_cast<std::size_t>(-1) >> 1U)) {
        p <<= 1U;
    }
    return p;
}

class spsc_ring_indices {
public:
    spsc_ring_indices() noexcept = default;

    explicit spsc_ring_indices(std::size_t requested_capacity) noexcept {
        init(requested_capacity);
    }

    spsc_ring_indices(const spsc_ring_indices&) = delete;
    spsc_ring_indices& operator=(const spsc_ring_indices&) = delete;
    spsc_ring_indices(spsc_ring_indices&&) = delete;
    spsc_ring_indices& operator=(spsc_ring_indices&&) = delete;

    void init(std::size_t requested_capacity) noexcept {
        requested_cap_ = requested_capacity;
        ring_cap_ = spsc_next_pow2(requested_capacity);
        mask_ = ring_cap_ - 1;
        head_.store(0, std::memory_order_relaxed);
        cached_tail_ = 0;
        tail_.store(0, std::memory_order_relaxed);
        cached_head_ = 0;
    }

    [[nodiscard]] bool try_begin_push(std::size_t& out_slot, std::size_t& out_head) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if ((head - cached_tail_) >= requested_cap_) {
            cached_tail_ = tail_.load(std::memory_order_acquire);
            if ((head - cached_tail_) >= requested_cap_) {
                return false;
            }
        }
        out_slot = head & mask_;
        out_head = head;
        return true;
    }

    void commit_push(std::size_t head) noexcept {
        head_.store(head + 1, std::memory_order_release);
    }

    [[nodiscard]] bool try_begin_pop(std::size_t& out_slot, std::size_t& out_tail) noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (cached_head_ == tail) {
            cached_head_ = head_.load(std::memory_order_acquire);
            if (cached_head_ == tail) {
                return false;
            }
        }
        out_slot = tail & mask_;
        out_tail = tail;
        return true;
    }

    void commit_pop(std::size_t tail) noexcept { tail_.store(tail + 1, std::memory_order_release); }

    [[nodiscard]] std::size_t head_relaxed() const noexcept {
        return head_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::size_t tail_relaxed() const noexcept {
        return tail_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::size_t approx_size() const noexcept {
        const std::size_t h = head_.load(std::memory_order_acquire);
        const std::size_t t = tail_.load(std::memory_order_acquire);
        return h >= t ? (h - t) : 0;
    }

    [[nodiscard]] std::size_t ring_capacity() const noexcept { return ring_cap_; }
    [[nodiscard]] std::size_t capacity() const noexcept { return requested_cap_; }
    [[nodiscard]] std::size_t mask() const noexcept { return mask_; }

private:
    std::size_t requested_cap_{0};
    std::size_t ring_cap_{0};
    std::size_t mask_{0};

    alignas(MTHREAD_SYNC_CACHE_LINE_SIZE) std::atomic<std::size_t> head_{0};
    std::size_t cached_tail_{0};

    alignas(MTHREAD_SYNC_CACHE_LINE_SIZE) std::atomic<std::size_t> tail_{0};
    std::size_t cached_head_{0};
};

} // namespace mthread::sync

#endif // MTHREAD_SYNC_SPSC_RING_HPP
