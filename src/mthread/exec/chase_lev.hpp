#ifndef MTHREAD_EXEC_CHASE_LEV_HPP
#define MTHREAD_EXEC_CHASE_LEV_HPP

// Shared Chase-Lev work-stealing deque (Lê et al., PPoPP 2013).
// Compiled by both mthread.exec (module GMF/implementation) and GenMC litmus tests
// (-DMTHREAD_MODEL_CHECK=1) so weak-memory verification cannot drift from production code.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <type_traits>

#ifndef MTHREAD_EXEC_CACHE_LINE_SIZE
#if defined(__APPLE__) && defined(__aarch64__)
#define MTHREAD_EXEC_CACHE_LINE_SIZE 128
#else
#define MTHREAD_EXEC_CACHE_LINE_SIZE 64
#endif
#endif

#ifndef MTHREAD_CHASE_LEV_STATIC_CAPACITY
#define MTHREAD_CHASE_LEV_STATIC_CAPACITY 8
#endif

namespace mthread::exec {

enum class steal_result : std::uint8_t {
    empty,
    abort,
    value,
};

template <typename T> class chase_lev_deque {
    static_assert(std::is_trivially_copyable_v<T>, "chase_lev_deque stores trivially copyable T");

    struct ring_buffer {
#if defined(MTHREAD_MODEL_CHECK)
        static constexpr std::int64_t capacity = MTHREAD_CHASE_LEV_STATIC_CAPACITY;
        static constexpr std::int64_t mask = capacity - 1;
        std::atomic<T> slots[capacity];

        [[nodiscard]] T load(std::int64_t index) const noexcept {
            return slots[static_cast<std::size_t>(index) & static_cast<std::size_t>(mask)].load(
                std::memory_order_relaxed);
        }

        void store(std::int64_t index, T item) noexcept {
            slots[static_cast<std::size_t>(index) & static_cast<std::size_t>(mask)].store(
                item, std::memory_order_relaxed);
        }
#else
        std::int64_t capacity{0};
        std::int64_t mask{0};
        std::atomic<T>* slots{nullptr};
        ring_buffer* retired_prev{nullptr};

        static ring_buffer* create(std::int64_t cap) noexcept {
            auto* buf = new (std::nothrow) ring_buffer{};
            if (buf == nullptr) {
                return nullptr;
            }
            auto* mem = new (std::nothrow) std::atomic<T>[static_cast<std::size_t>(cap)]();
            if (mem == nullptr) {
                delete buf;
                return nullptr;
            }
            buf->capacity = cap;
            buf->mask = cap - 1;
            buf->slots = mem;
            return buf;
        }

        void destroy() noexcept {
            delete[] slots;
            delete this;
        }

        [[nodiscard]] T load(std::int64_t index) const noexcept {
            return slots[static_cast<std::size_t>(index) & static_cast<std::size_t>(mask)].load(
                std::memory_order_relaxed);
        }

        void store(std::int64_t index, T item) noexcept {
            slots[static_cast<std::size_t>(index) & static_cast<std::size_t>(mask)].store(
                item, std::memory_order_relaxed);
        }
#endif
    };

#if !defined(MTHREAD_MODEL_CHECK)
    ring_buffer* grow(ring_buffer* old_buf, std::int64_t b, std::int64_t t) noexcept {
        if (old_buf->capacity > (std::numeric_limits<std::int64_t>::max() / 2)) {
            return nullptr;
        }
        ring_buffer* next = ring_buffer::create(old_buf->capacity * 2);
        if (next == nullptr) {
            return nullptr;
        }
        for (std::int64_t i = t; i < b; ++i) {
            next->store(i, old_buf->load(i));
        }
        old_buf->retired_prev = retired_head_;
        retired_head_ = old_buf;
        buffer_.store(next, std::memory_order_release);
        return next;
    }
#endif

public:
#if defined(MTHREAD_MODEL_CHECK)
    static_assert((MTHREAD_CHASE_LEV_STATIC_CAPACITY & (MTHREAD_CHASE_LEV_STATIC_CAPACITY - 1)) ==
                      0,
                  "MTHREAD_CHASE_LEV_STATIC_CAPACITY must be a power of two");

    chase_lev_deque() noexcept : buffer_(&static_buf_) {
        for (std::int64_t i = 0; i < ring_buffer::capacity; ++i) {
            static_buf_.store(i, T{});
        }
    }
    ~chase_lev_deque() noexcept = default;
#else
    explicit chase_lev_deque(std::size_t initial_capacity = 64) noexcept {
        constexpr std::size_t max_cap = (static_cast<std::size_t>(-1) >> 1U) + 1U;
        const std::size_t target = initial_capacity > max_cap ? max_cap : initial_capacity;
        std::size_t cap = 16;
        while (cap < target) {
            cap *= 2;
        }
        buffer_.store(ring_buffer::create(static_cast<std::int64_t>(cap)),
                      std::memory_order_relaxed);
    }

    ~chase_lev_deque() noexcept {
        ring_buffer* cur = buffer_.load(std::memory_order_relaxed);
        if (cur != nullptr) {
            cur->destroy();
        }
        ring_buffer* retired = retired_head_;
        while (retired != nullptr) {
            ring_buffer* prev = retired->retired_prev;
            retired->destroy();
            retired = prev;
        }
    }
#endif

    chase_lev_deque(const chase_lev_deque&) = delete;
    chase_lev_deque& operator=(const chase_lev_deque&) = delete;
    chase_lev_deque(chase_lev_deque&&) = delete;
    chase_lev_deque& operator=(chase_lev_deque&&) = delete;

    // Owner-only push at bottom. Returns false only if allocation fails (or static ring is full).
    bool push(T item) noexcept {
        const std::int64_t b = bottom_.load(std::memory_order_relaxed);
        const std::int64_t t = top_.load(std::memory_order_acquire);
        ring_buffer* a = buffer_.load(std::memory_order_relaxed);
        if (a == nullptr) {
            return false;
        }
        if (b - t > a->mask) {
#if defined(MTHREAD_MODEL_CHECK)
            return false;
#else
            a = grow(a, b, t);
            if (a == nullptr) {
                return false;
            }
#endif
        }
        a->store(b, item);
        // Keep the explicit release fence for GenMC/formal equivalence AND use a release store on
        // bottom_ so TSan observes the exact push->steal happens-before edge.
        std::atomic_thread_fence(std::memory_order_release);
        bottom_.store(b + 1, std::memory_order_release);
        return true;
    }

    // Owner-only LIFO pop from bottom.
    // The seq_cst fence between bottom store and top load prevents AArch64 store-load reordering.
    bool pop(T& out) noexcept {
        const std::int64_t b = bottom_.load(std::memory_order_relaxed) - 1;
        ring_buffer* a = buffer_.load(std::memory_order_relaxed);
        if (a == nullptr) {
            return false;
        }
        bottom_.store(b, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        std::int64_t t = top_.load(std::memory_order_relaxed);
        if (t <= b) {
            out = a->load(b);
            if (t == b) {
                if (!top_.compare_exchange_strong(t, t + 1, std::memory_order_seq_cst,
                                                  std::memory_order_relaxed)) {
                    bottom_.store(b + 1, std::memory_order_relaxed);
                    return false;
                }
                bottom_.store(b + 1, std::memory_order_relaxed);
            }
            return true;
        }
        bottom_.store(b + 1, std::memory_order_relaxed);
        return false;
    }

    // Concurrent thief FIFO steal from top.
    steal_result steal(T& out) noexcept {
        std::int64_t t = top_.load(std::memory_order_acquire);
        std::atomic_thread_fence(std::memory_order_seq_cst);
        const std::int64_t b = bottom_.load(std::memory_order_acquire);
        if (t < b) {
            ring_buffer* a = buffer_.load(std::memory_order_acquire);
            if (a == nullptr) {
                return steal_result::empty;
            }
            out = a->load(t);
            if (!top_.compare_exchange_strong(t, t + 1, std::memory_order_seq_cst,
                                              std::memory_order_relaxed)) {
                return steal_result::abort;
            }
            return steal_result::value;
        }
        return steal_result::empty;
    }

private:
    alignas(MTHREAD_EXEC_CACHE_LINE_SIZE) std::atomic<std::int64_t> top_{0};
    alignas(MTHREAD_EXEC_CACHE_LINE_SIZE) std::atomic<std::int64_t> bottom_{0};
    alignas(MTHREAD_EXEC_CACHE_LINE_SIZE) std::atomic<ring_buffer*> buffer_{nullptr};
#if defined(MTHREAD_MODEL_CHECK)
    ring_buffer static_buf_;
#else
    ring_buffer* retired_head_{nullptr};
#endif
};

} // namespace mthread::exec

#endif // MTHREAD_EXEC_CHASE_LEV_HPP
