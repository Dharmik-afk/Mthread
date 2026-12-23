module;
#include <mthread/macros.hpp>

export module mthread.sync:queue;

import std;
import mthread.core;

export namespace mthread {

template <typename T>
    requires std::move_constructible<T>
class queue;

template <typename T>
    requires std::move_constructible<T>
[[nodiscard]] result<queue<T>> make_queue(std::size_t size);

template <typename T>
    requires std::move_constructible<T>
class queue {
    struct queue_shared {
        std::mutex mtx;
        std::condition_variable cv_not_full;
        std::condition_variable cv_not_empty;
        std::size_t capacity{0};
        bool closed{false};
        std::deque<T> items;

        explicit queue_shared(std::size_t cap) noexcept : capacity(cap) {}
    };

public:
    inline queue() noexcept = default;

    [[nodiscard]] result<void> put(T item, const wait_options& opts = {}) const {
        auto s = shared_;
        if (!s) {
            return fail(errc::closed);
        }
        auto hook = core::detail::make_wakeup_hook(opts.stop, s->mtx, s->cv_not_full);
        {
            std::unique_lock lk(s->mtx);
            auto waited = core::detail::wait_with_options(lk, s->cv_not_full, opts, [&] {
                return s->closed || s->items.size() < s->capacity;
            });
            if (!waited) {
                return fail(waited.error());
            }
            if (s->closed) {
                return fail(errc::closed);
            }
            s->items.push_back(std::move(item));
        }
        s->cv_not_empty.notify_one();
        return ok();
    }

    [[nodiscard]] result<T> get(const wait_options& opts = {}) const {
        auto s = shared_;
        if (!s) {
            return fail(errc::closed);
        }
        auto hook = core::detail::make_wakeup_hook(opts.stop, s->mtx, s->cv_not_empty);
        std::optional<T> out;
        {
            std::unique_lock lk(s->mtx);
            auto waited = core::detail::wait_with_options(
                lk, s->cv_not_empty, opts, [&] { return !s->items.empty() || s->closed; });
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

    void close() const noexcept {
        auto s = shared_;
        if (!s) {
            return;
        }
        {
            std::scoped_lock lk(s->mtx);
            s->closed = true;
        }
        s->cv_not_full.notify_all();
        s->cv_not_empty.notify_all();
    }

private:
    template <typename U>
        requires std::move_constructible<U>
    friend result<queue<U>> make_queue(std::size_t size);

    explicit queue(std::shared_ptr<queue_shared> shared) noexcept : shared_(std::move(shared)) {}

    std::shared_ptr<queue_shared> shared_;
};

template <typename T>
    requires std::move_constructible<T>
[[nodiscard]] inline result<queue<T>> make_queue(std::size_t size) {
    if (size < 1) {
        return fail(errc::invalid_argument);
    }
    return ok(queue<T>{std::make_shared<typename queue<T>::queue_shared>(size)});
}

} // namespace mthread
