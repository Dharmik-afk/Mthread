module;
#include <mthread/macros.hpp>

export module mthread.sync:watch;

import std;
import mthread.core;
import mthread.wait;

namespace mthread::sync {

template <typename T> struct watch_shared {
    std::mutex mtx;
    std::condition_variable cv;
    T value;
    std::uint64_t version{0};
    bool is_closed{false};
    cache_aligned<std::atomic<std::uint64_t>> atomic_version{0};

    explicit inline watch_shared(T initial) : value(std::move(initial)) {}

    inline void close() noexcept {
        {
            std::scoped_lock lk(mtx);
            is_closed = true;
        }
        cv.notify_all();
    }
};

} // namespace mthread::sync

export namespace mthread {

template <typename T>
    requires std::copy_constructible<T> && std::move_constructible<T>
class watch;

template <typename T>
    requires std::copy_constructible<T> && std::move_constructible<T>
class watch_sender {
public:
    inline ~watch_sender() noexcept {
        if (shared_) {
            shared_->close();
        }
    }

    watch_sender(const watch_sender&) = delete;
    watch_sender& operator=(const watch_sender&) = delete;

    inline watch_sender(watch_sender&&) noexcept = default;
    inline watch_sender& operator=(watch_sender&& other) noexcept {
        if (this != &other) {
            if (shared_) {
                shared_->close();
            }
            shared_ = std::move(other.shared_);
        }
        return *this;
    }

    inline void store(T value) {
        MTHREAD_REQUIRE(shared_ != nullptr);
        {
            std::scoped_lock lk(shared_->mtx);
            shared_->value = std::move(value);
            ++shared_->version;
            shared_->atomic_version.value.store(shared_->version, std::memory_order_release);
        }
        shared_->cv.notify_all();
    }

    inline void close() noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        shared_->close();
    }

    [[nodiscard]] inline bool closed() const noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        std::scoped_lock lk(shared_->mtx);
        return shared_->is_closed;
    }

private:
    friend class watch<T>;

    explicit inline watch_sender(std::shared_ptr<sync::watch_shared<T>> shared) noexcept
        : shared_(std::move(shared)) {}

    std::shared_ptr<sync::watch_shared<T>> shared_;
};

template <typename T>
    requires std::copy_constructible<T> && std::move_constructible<T>
class watch_receiver {
public:
    inline ~watch_receiver() noexcept {
        if (shared_) {
            shared_->close();
        }
    }

    watch_receiver(const watch_receiver&) = delete;
    watch_receiver& operator=(const watch_receiver&) = delete;

    inline watch_receiver(watch_receiver&&) noexcept = default;
    inline watch_receiver& operator=(watch_receiver&& other) noexcept {
        if (this != &other) {
            if (shared_) {
                shared_->close();
            }
            shared_ = std::move(other.shared_);
        }
        return *this;
    }

    [[nodiscard]] inline T load() const {
        MTHREAD_REQUIRE(shared_ != nullptr);
        std::scoped_lock lk(shared_->mtx);
        return shared_->value;
    }

    [[nodiscard]] inline std::uint64_t version() const noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        return shared_->atomic_version.value.load(std::memory_order_acquire);
    }

    [[nodiscard]] inline result<std::pair<T, std::uint64_t>>
    await_change(std::uint64_t seen_version, const stop_token& tok = {}) {
        return await_change_in(deadline::never(), seen_version, tok);
    }

    [[nodiscard]] inline result<std::pair<T, std::uint64_t>>
    await_change_in(deadline d, std::uint64_t seen_version, const stop_token& tok = {}) {
        auto s = shared_;
        MTHREAD_REQUIRE(s != nullptr);
        auto hook = wait::make_wakeup_hook(tok, s->mtx, s->cv);
        {
            std::unique_lock lk(s->mtx);
            auto waited = wait::wait_until(
                lk, s->cv, d, tok, [&] { return s->version != seen_version || s->is_closed; });
            if (!waited) {
                return fail(waited.error());
            }
            // Update wins over close so no published value is lost.
            if (s->version != seen_version) {
                return ok(std::pair<T, std::uint64_t>{s->value, s->version});
            }
            return fail(errc::closed);
        }
    }

    [[nodiscard]] inline bool closed() const noexcept {
        MTHREAD_REQUIRE(shared_ != nullptr);
        std::scoped_lock lk(shared_->mtx);
        return shared_->is_closed;
    }

private:
    friend class watch<T>;

    explicit inline watch_receiver(std::shared_ptr<sync::watch_shared<T>> shared) noexcept
        : shared_(std::move(shared)) {}

    std::shared_ptr<sync::watch_shared<T>> shared_;
};

template <typename T>
    requires std::copy_constructible<T> && std::move_constructible<T>
class watch {
public:
    [[nodiscard]] static inline result<std::pair<watch_sender<T>, watch_receiver<T>>>
    create(T initial) {
        auto shared = std::make_shared<sync::watch_shared<T>>(std::move(initial));
        return ok(std::pair<watch_sender<T>, watch_receiver<T>>{
            watch_sender<T>{shared}, watch_receiver<T>{std::move(shared)}});
    }
};

} // namespace mthread
