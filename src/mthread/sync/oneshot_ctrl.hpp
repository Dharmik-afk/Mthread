#ifndef MTHREAD_SYNC_ONESHOT_CTRL_HPP
#define MTHREAD_SYNC_ONESHOT_CTRL_HPP

// Shared lock-free oneshot atomic state machine.
// Compiled by both mthread.sync (via sync.cpp GMF) and GenMC litmus tests
// (-DMTHREAD_MODEL_CHECK=1) so completion-wins-over-close semantics match production code.

#include <atomic>
#include <cstdint>

#ifndef MTHREAD_SYNC_CACHE_LINE_SIZE
#if defined(__APPLE__) && defined(__aarch64__)
#define MTHREAD_SYNC_CACHE_LINE_SIZE 128
#else
#define MTHREAD_SYNC_CACHE_LINE_SIZE 64
#endif
#endif

namespace mthread::sync {

enum class oneshot_op : std::uint8_t {
    ok = 0,
    would_block = 1,
    closed = 2,
};

class oneshot_ctrl {
    static constexpr std::uint8_t k_empty = 0;
    static constexpr std::uint8_t k_writing = 1;
    static constexpr std::uint8_t k_ready = 2;
    static constexpr std::uint8_t k_taken = 3;
    static constexpr std::uint8_t k_phase_mask = 0x03U;
    static constexpr std::uint8_t k_closed_bit = 0x04U;

public:
    oneshot_ctrl() noexcept = default;

    oneshot_ctrl(const oneshot_ctrl&) = delete;
    oneshot_ctrl& operator=(const oneshot_ctrl&) = delete;
    oneshot_ctrl(oneshot_ctrl&&) = delete;
    oneshot_ctrl& operator=(oneshot_ctrl&&) = delete;

    void reset() noexcept { state_.store(k_empty, std::memory_order_relaxed); }

    [[nodiscard]] oneshot_op try_begin_put() noexcept {
        std::uint8_t s = state_.load(std::memory_order_acquire);
        for (;;) {
            if ((s & k_closed_bit) != 0U) {
                return oneshot_op::closed;
            }
            if ((s & k_phase_mask) != k_empty) {
                return oneshot_op::would_block;
            }
            const auto next = static_cast<std::uint8_t>((s & ~k_phase_mask) | k_writing);
            if (state_.compare_exchange_weak(s, next, std::memory_order_acq_rel,
                                             std::memory_order_acquire)) {
                return oneshot_op::ok;
            }
        }
    }

    // Publishes the constructed value. Preserves the closed bit if the receiver closed
    // concurrently so completion always wins over close.
    void commit_put() noexcept {
        std::uint8_t s = state_.load(std::memory_order_relaxed);
        for (;;) {
            const auto next = static_cast<std::uint8_t>((s & ~k_phase_mask) | k_ready);
            if (state_.compare_exchange_weak(s, next, std::memory_order_release,
                                             std::memory_order_relaxed)) {
                return;
            }
        }
    }

    // Rolls back k_writing -> k_empty if value construction throws, preserving k_closed_bit.
    void abort_put() noexcept {
        std::uint8_t s = state_.load(std::memory_order_relaxed);
        for (;;) {
            const auto next = static_cast<std::uint8_t>(s & ~k_phase_mask);
            if (state_.compare_exchange_weak(s, next, std::memory_order_release,
                                             std::memory_order_relaxed)) {
                return;
            }
        }
    }

    [[nodiscard]] oneshot_op try_begin_take() noexcept {
        std::uint8_t s = state_.load(std::memory_order_acquire);
        for (;;) {
            if ((s & k_phase_mask) == k_ready) {
                const auto next = static_cast<std::uint8_t>((s & ~k_phase_mask) | k_taken);
                if (state_.compare_exchange_weak(s, next, std::memory_order_acq_rel,
                                                 std::memory_order_acquire)) {
                    return oneshot_op::ok;
                }
                continue;
            }
            if ((s & k_closed_bit) != 0U) {
                return oneshot_op::closed;
            }
            return oneshot_op::would_block;
        }
    }

    void close() noexcept { state_.fetch_or(k_closed_bit, std::memory_order_acq_rel); }

    [[nodiscard]] bool is_closed() const noexcept {
        return (state_.load(std::memory_order_acquire) & k_closed_bit) != 0U;
    }

    [[nodiscard]] bool is_ready() const noexcept {
        return (state_.load(std::memory_order_acquire) & k_phase_mask) == k_ready;
    }

    [[nodiscard]] bool is_filled() const noexcept {
        const auto phase =
            static_cast<std::uint8_t>(state_.load(std::memory_order_acquire) & k_phase_mask);
        return phase == k_writing || phase == k_ready || phase == k_taken;
    }

private:
    alignas(MTHREAD_SYNC_CACHE_LINE_SIZE) std::atomic<std::uint8_t> state_{k_empty};
};

} // namespace mthread::sync

#endif // MTHREAD_SYNC_ONESHOT_CTRL_HPP
