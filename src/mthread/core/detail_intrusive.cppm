module;
#include <mthread/macros.hpp>

export module mthread.core:intrusive;

import std;
import :cache_line;

export namespace mthread::core::detail {

struct spin_backoff {
    static constexpr std::uint32_t pause_limit = 64;
    std::uint32_t spins{0};

    inline void wait() noexcept {
        if (spins < pause_limit) {
            ++spins;
            cpu_pause();
        } else {
            cpu_yield();
        }
    }
};

template <typename T> struct intrusive_slist_hook {
    T* next = nullptr;
    bool linked = false;

    [[nodiscard]] inline bool is_linked() const noexcept { return linked; }
    inline void reset() noexcept {
        next = nullptr;
        linked = false;
    }
};

template <typename T, intrusive_slist_hook<T> T::* Hook> class intrusive_slist {
public:
    intrusive_slist() noexcept = default;
    ~intrusive_slist() noexcept = default;

    intrusive_slist(const intrusive_slist&) = delete;
    intrusive_slist& operator=(const intrusive_slist&) = delete;

    intrusive_slist(intrusive_slist&& other) noexcept
        : head_(std::exchange(other.head_, nullptr)), tail_(std::exchange(other.tail_, nullptr)) {}

    intrusive_slist& operator=(intrusive_slist&& other) noexcept {
        if (this != &other) {
            clear();
            head_ = std::exchange(other.head_, nullptr);
            tail_ = std::exchange(other.tail_, nullptr);
        }
        return *this;
    }

    [[nodiscard]] inline bool is_empty() const noexcept { return head_ == nullptr; }
    [[nodiscard]] inline T* front() const noexcept { return head_; }
    [[nodiscard]] inline T* back() const noexcept { return tail_; }

    inline void push_front(T& item) noexcept {
        auto& h = item.*Hook;
        MTHREAD_ASSERT(!h.is_linked());
        h.next = head_;
        h.linked = true;
        head_ = &item;
        if (tail_ == nullptr) {
            tail_ = &item;
        }
    }

    inline void push_back(T& item) noexcept {
        auto& h = item.*Hook;
        MTHREAD_ASSERT(!h.is_linked());
        h.next = nullptr;
        h.linked = true;
        if (tail_ != nullptr) {
            (tail_->*Hook).next = &item;
        } else {
            head_ = &item;
        }
        tail_ = &item;
    }

    inline T* pop_front() noexcept {
        if (head_ == nullptr) {
            return nullptr;
        }
        T* item = head_;
        auto& h = item->*Hook;
        head_ = h.next;
        if (head_ == nullptr) {
            tail_ = nullptr;
        }
        h.reset();
        return item;
    }

    [[nodiscard]] inline intrusive_slist take_all() noexcept { return std::move(*this); }

    inline void clear() noexcept {
        while (pop_front() != nullptr) {
        }
    }

private:
    T* head_ = nullptr;
    T* tail_ = nullptr;
};

template <typename T> struct intrusive_dlist_hook {
    T* prev = nullptr;
    T* next = nullptr;
    bool linked = false;

    [[nodiscard]] inline bool is_linked() const noexcept { return linked; }
    inline void reset() noexcept {
        prev = nullptr;
        next = nullptr;
        linked = false;
    }
};

template <typename T, intrusive_dlist_hook<T> T::* Hook> class intrusive_dlist {
public:
    intrusive_dlist() noexcept = default;
    ~intrusive_dlist() noexcept = default;

    intrusive_dlist(const intrusive_dlist&) = delete;
    intrusive_dlist& operator=(const intrusive_dlist&) = delete;

    intrusive_dlist(intrusive_dlist&& other) noexcept
        : head_(std::exchange(other.head_, nullptr)), tail_(std::exchange(other.tail_, nullptr)) {}

    intrusive_dlist& operator=(intrusive_dlist&& other) noexcept {
        if (this != &other) {
            clear();
            head_ = std::exchange(other.head_, nullptr);
            tail_ = std::exchange(other.tail_, nullptr);
        }
        return *this;
    }

    [[nodiscard]] inline bool is_empty() const noexcept { return head_ == nullptr; }
    [[nodiscard]] inline T* front() const noexcept { return head_; }
    [[nodiscard]] inline T* back() const noexcept { return tail_; }

    inline void push_front(T& item) noexcept {
        auto& h = item.*Hook;
        MTHREAD_ASSERT(!h.is_linked());
        h.prev = nullptr;
        h.next = head_;
        h.linked = true;
        if (head_ != nullptr) {
            (head_->*Hook).prev = &item;
        } else {
            tail_ = &item;
        }
        head_ = &item;
    }

    inline void push_back(T& item) noexcept {
        auto& h = item.*Hook;
        MTHREAD_ASSERT(!h.is_linked());
        h.prev = tail_;
        h.next = nullptr;
        h.linked = true;
        if (tail_ != nullptr) {
            (tail_->*Hook).next = &item;
        } else {
            head_ = &item;
        }
        tail_ = &item;
    }

    inline T* pop_front() noexcept {
        if (head_ == nullptr) {
            return nullptr;
        }
        T* item = head_;
        erase(*item);
        return item;
    }

    inline T* pop_back() noexcept {
        if (tail_ == nullptr) {
            return nullptr;
        }
        T* item = tail_;
        erase(*item);
        return item;
    }

    inline void erase(T& item) noexcept {
        auto& h = item.*Hook;
        if (!h.is_linked()) {
            return;
        }
        if (h.prev != nullptr) {
            (h.prev->*Hook).next = h.next;
        } else if (head_ == &item) {
            head_ = h.next;
        }
        if (h.next != nullptr) {
            (h.next->*Hook).prev = h.prev;
        } else if (tail_ == &item) {
            tail_ = h.prev;
        }
        h.reset();
    }

    inline void splice_back(intrusive_dlist& other) noexcept {
        if (this == &other || other.is_empty()) {
            return;
        }
        if (is_empty()) {
            head_ = std::exchange(other.head_, nullptr);
            tail_ = std::exchange(other.tail_, nullptr);
            return;
        }
        (tail_->*Hook).next = other.head_;
        (other.head_->*Hook).prev = tail_;
        tail_ = std::exchange(other.tail_, nullptr);
        other.head_ = nullptr;
    }

    inline void clear() noexcept {
        while (pop_front() != nullptr) {
        }
    }

private:
    T* head_ = nullptr;
    T* tail_ = nullptr;
};

struct noop_callback {
    inline void operator()() const noexcept {}
};

} // namespace mthread::core::detail
