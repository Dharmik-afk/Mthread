module;
#include <mthread/macros.hpp>

export module mthread.sync:queue;

import std;
import mthread.core;
import mthread.wait;

export namespace mthread {

template <typename T>
    requires std::move_constructible<T>
class queue {
    struct queue_shared {
        std::mutex mtx;
        std::condition_variable cv_not_full;
        std::condition_variable cv_not_empty;
        std::size_t cap{0};
        bool is_closed{false};
        std::deque<T> items;

        explicit inline queue_shared(std::size_t c) noexcept : cap(c) {}
    };

    template <typename PushFn>
    result<void> put_impl(deadline d, const stop_token& st, PushFn&& push_fn) {
        auto s = shared_;
        MTHREAD_REQUIRE(s != nullptr);
        auto hook = wait::make_wakeup_hook(st, s->mtx, s->cv_not_full);
        {
            std::unique_lock lk(s->mtx);
            auto waited = wait::wait_until(lk, s->cv_not_full, d, st, [&] {
                return s->is_closed || s->items.size() < s->cap;
            });
            if (!waited) {
                return fail(waited.error());
            }
            if (s->is_closed) {
                return fail(errc::closed);
            }
            std::forward<PushFn>(push_fn)(s->items);
        }
        s->cv_not_empty.notify_one();
        return ok();
    }

    explicit inline queue(std::shared_ptr<queue_shared> shared) noexcept
        : shared_(std::move(shared)) {}

public:
    explicit inline queue(std::size_t cap) {
        MTHREAD_REQUIRE(cap > 0);
        shared_ = std::make_shared<queue_shared>(cap);
    }

    inline ~queue() noexcept = default;

    queue(const queue&) = delete;
    queue& operator=(const queue&) = delete;

    inline queue(queue&&) noexcept = default;
    inline queue& operator=(queue&&) noexcept = default;

    [[nodiscard]] static inline result<queue<T>> create(std::size_t cap) {
        if (cap == 0) {
            return fail(errc::invalid_argument);
        }
        return ok(queue<T>{std::make_shared<queue_shared>(cap)});
    }

    [[nodiscard]] inline result<void> put(T&& value, const stop_token& st = {}) {
        return put_in(deadline::never(), std::move(value), st);
    }

    [[nodiscard]] inline result<void> put(const T& value, const stop_token& st = {})
        requires std::copy_constructible<T>
    {
        return put_in(deadline::never(), value, st);
    }

    [[nodiscard]] inline result<void> put_in(deadline d, T&& value, const stop_token& st = {}) {
        return put_impl(d, st, [&](std::deque<T>& items) { items.push_back(std::move(value)); });
    }

    [[nodiscard]] inline result<void> put_in(deadline d, const T& value, const stop_token& st = {})
        requires std::copy_constructible<T>
    {
        return put_impl(d, st, [&](std::deque<T>& items) { items.push_back(value); });
    }

    [[nodiscard]] inline result<T> get(const stop_token& st = {}) {
        return get_in(deadline::never(), st);
    }

    [[nodiscard]] inline result<T> get_in(deadline d, const stop_token& st = {}) {
        auto s = shared_;
        MTHREAD_REQUIRE(s != nullptr);
        auto hook = wait::make_wakeup_hook(st, s->mtx, s->cv_not_empty);
        std::optional<T> out;
        {
            std::unique_lock lk(s->mtx);
            auto waited = wait::wait_until(lk, s->cv_not_empty, d, st,
                                           [&] { return !s->items.empty() || s->is_closed; });
            if (!waited) {
                return fail(waited.error());
            }
            if (s->items.empty()) {
                return fail(errc::closed);
            }
            out.emplace(std::move(s->items.front()));
            s->items.pop_front();
        }
        s->cv_not_full.notify_one();
        return ok(std::move(*out));
    }

    inline void close() noexcept {
        auto s = shared_;
        MTHREAD_REQUIRE(s != nullptr);
        {
            std::scoped_lock lk(s->mtx);
            s->is_closed = true;
        }
        s->cv_not_full.notify_all();
        s->cv_not_empty.notify_all();
    }

    [[nodiscard]] inline bool closed() const noexcept {
        auto s = shared_;
        MTHREAD_REQUIRE(s != nullptr);
        std::scoped_lock lk(s->mtx);
        return s->is_closed;
    }

    [[nodiscard]] inline std::size_t size() const noexcept {
        auto s = shared_;
        MTHREAD_REQUIRE(s != nullptr);
        std::scoped_lock lk(s->mtx);
        return s->items.size();
    }

    [[nodiscard]] inline std::size_t capacity() const noexcept {
        auto s = shared_;
        MTHREAD_REQUIRE(s != nullptr);
        return s->cap;
    }

private:
    std::shared_ptr<queue_shared> shared_;
};

} // namespace mthread
