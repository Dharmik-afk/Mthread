#ifndef MTHREAD_EXEC_DETAIL_EVENTCOUNT_HPP
#define MTHREAD_EXEC_DETAIL_EVENTCOUNT_HPP

// Shared lock-free two-phase eventcount state machine.
// Compiled by both mthread.exec and GenMC litmus tests (-DMTHREAD_MODEL_CHECK=1) so the
// seq_cst prepare_wait / notify handshake verified under GenMC matches production code.

#include <atomic>
#include <cstdint>

#if !defined(MTHREAD_MODEL_CHECK)
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#endif

#ifndef MTHREAD_DETAIL_CACHE_LINE_SIZE
#if defined(__APPLE__) && defined(__aarch64__)
#define MTHREAD_DETAIL_CACHE_LINE_SIZE 128
#else
#define MTHREAD_DETAIL_CACHE_LINE_SIZE 64
#endif
#endif

namespace mthread::exec::internal {

class eventcount {
    static constexpr std::uint64_t waiter_inc = 1ULL;
    static constexpr std::uint64_t epoch_inc = 1ULL << 32;
    static constexpr std::uint64_t waiter_mask = 0xFFFFFFFFULL;

public:
    eventcount() noexcept = default;
    ~eventcount() noexcept = default;

    eventcount(const eventcount&) = delete;
    eventcount& operator=(const eventcount&) = delete;
    eventcount(eventcount&&) = delete;
    eventcount& operator=(eventcount&&) = delete;

    // Phase 1 (waiter): announce waiter and establish seq_cst fence before predicate re-check.
    std::uint64_t prepare_wait() noexcept {
        const std::uint64_t prev = state_.fetch_add(waiter_inc, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        return prev >> 32;
    }

    // Waiter abort path when predicate became true after prepare_wait().
    void cancel_wait() noexcept { state_.fetch_sub(waiter_inc, std::memory_order_relaxed); }

    [[nodiscard]] bool epoch_changed(std::uint64_t epoch) const noexcept {
        return (state_.load(std::memory_order_acquire) >> 32) != epoch;
    }

#if defined(MTHREAD_MODEL_CHECK)
    void notify_signal() noexcept {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if ((state_.load(std::memory_order_relaxed) & waiter_mask) == 0) {
            return;
        }
        state_.fetch_add(epoch_inc, std::memory_order_release);
    }

    void finish_wait() noexcept { state_.fetch_sub(waiter_inc, std::memory_order_relaxed); }
#else
    void notify(bool all) noexcept {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        if ((state_.load(std::memory_order_relaxed) & waiter_mask) == 0) {
            return;
        }
        {
            std::scoped_lock lk(mtx_);
            state_.fetch_add(epoch_inc, std::memory_order_relaxed);
        }
        if (all) {
            cv_.notify_all();
        } else {
            cv_.notify_one();
        }
    }

    void commit_wait(std::uint64_t epoch) noexcept {
        {
            std::unique_lock lk(mtx_);
            cv_.wait(lk, [&] { return (state_.load(std::memory_order_relaxed) >> 32) != epoch; });
        }
        state_.fetch_sub(waiter_inc, std::memory_order_relaxed);
    }

    // Timed park capped at <= 24h so Android Bionic pthread_cond_timedwait never returns EINVAL.
    bool commit_wait_for(std::uint64_t epoch, std::chrono::nanoseconds max_wait) noexcept {
        constexpr auto max_slice =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::hours{24});
        const auto capped = std::min(max_wait, max_slice);
        bool notified = false;
        if (capped <= std::chrono::nanoseconds::zero()) {
            notified = (state_.load(std::memory_order_acquire) >> 32) != epoch;
        } else {
            std::unique_lock lk(mtx_);
            const auto now = std::chrono::steady_clock::now();
            const auto remaining = std::chrono::steady_clock::time_point::max() - now;
            const auto slice = std::min<std::chrono::nanoseconds>(capped, remaining);
            notified = cv_.wait_until(lk, now + slice, [&] {
                return (state_.load(std::memory_order_relaxed) >> 32) != epoch;
            });
        }
        state_.fetch_sub(waiter_inc, std::memory_order_relaxed);
        return notified;
    }
#endif

private:
    alignas(MTHREAD_DETAIL_CACHE_LINE_SIZE) std::atomic<std::uint64_t> state_{0};
#if !defined(MTHREAD_MODEL_CHECK)
    std::mutex mtx_{};
    std::condition_variable cv_{};
#endif
};

} // namespace mthread::exec::internal

#endif // MTHREAD_EXEC_DETAIL_EVENTCOUNT_HPP
