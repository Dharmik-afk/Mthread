module;
#include <mthread/macros.hpp>

export module mthread.sync:oneshot;

import std;
import mthread.core;

namespace mthread::sync {

struct oneshot_sync_state;

[[nodiscard]] MTHREAD_SYNC_API std::shared_ptr<oneshot_sync_state> make_oneshot_sync_state();
[[nodiscard]] MTHREAD_SYNC_API bool oneshot_is_closed(const oneshot_sync_state& state) noexcept;
MTHREAD_SYNC_API void oneshot_close(oneshot_sync_state& state) noexcept;
[[nodiscard]] MTHREAD_SYNC_API result<void>
oneshot_try_begin_put(oneshot_sync_state& state) noexcept;
MTHREAD_SYNC_API void oneshot_commit_put(oneshot_sync_state& state) noexcept;
MTHREAD_SYNC_API void oneshot_abort_put(oneshot_sync_state& state) noexcept;
[[nodiscard]] MTHREAD_SYNC_API result<void>
oneshot_try_begin_take(oneshot_sync_state& state) noexcept;
[[nodiscard]] MTHREAD_SYNC_API result<void> oneshot_wait_take(oneshot_sync_state& state, deadline d,
                                                              const stop_token& tok);

template <typename T> struct oneshot_storage {
    std::shared_ptr<oneshot_sync_state> sync_state;
    std::optional<T> value{};

    oneshot_storage() : sync_state(make_oneshot_sync_state()) {}
};

} // namespace mthread::sync

export namespace mthread {

template <typename T>
    requires std::move_constructible<T>
class oneshot;

template <typename T>
    requires std::move_constructible<T>
class oneshot_sender {
public:
    inline ~oneshot_sender() noexcept {
        if (storage_) {
            sync::oneshot_close(*storage_->sync_state);
        }
    }

    oneshot_sender(const oneshot_sender&) = delete;
    oneshot_sender& operator=(const oneshot_sender&) = delete;

    inline oneshot_sender(oneshot_sender&&) noexcept = default;
    inline oneshot_sender& operator=(oneshot_sender&& other) noexcept {
        if (this != &other) {
            if (storage_) {
                sync::oneshot_close(*storage_->sync_state);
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

    [[nodiscard]] inline result<void> put_in(deadline /*d*/, T&& value,
                                             const stop_token& tok = {}) {
        MTHREAD_REQUIRE(storage_ != nullptr);
        if (tok.requested()) {
            return fail(errc::cancelled);
        }
        return try_put(std::move(value));
    }

    [[nodiscard]] inline result<void> put_in(deadline /*d*/, const T& value,
                                             const stop_token& tok = {})
        requires std::copy_constructible<T>
    {
        MTHREAD_REQUIRE(storage_ != nullptr);
        if (tok.requested()) {
            return fail(errc::cancelled);
        }
        return try_put(value);
    }

    [[nodiscard]] inline result<void> try_put(T&& value) {
        MTHREAD_REQUIRE(storage_ != nullptr);
        auto r = sync::oneshot_try_begin_put(*storage_->sync_state);
        if (!r) {
            return r;
        }
#if !MTHREAD_NO_EXCEPTIONS
        try {
            storage_->value.emplace(std::move(value));
        } catch (...) {
            sync::oneshot_abort_put(*storage_->sync_state);
            throw;
        }
#else
        storage_->value.emplace(std::move(value));
#endif
        sync::oneshot_commit_put(*storage_->sync_state);
        return ok();
    }

    [[nodiscard]] inline result<void> try_put(const T& value)
        requires std::copy_constructible<T>
    {
        MTHREAD_REQUIRE(storage_ != nullptr);
        auto r = sync::oneshot_try_begin_put(*storage_->sync_state);
        if (!r) {
            return r;
        }
#if !MTHREAD_NO_EXCEPTIONS
        try {
            storage_->value.emplace(value);
        } catch (...) {
            sync::oneshot_abort_put(*storage_->sync_state);
            throw;
        }
#else
        storage_->value.emplace(value);
#endif
        sync::oneshot_commit_put(*storage_->sync_state);
        return ok();
    }

    inline void close() noexcept {
        MTHREAD_REQUIRE(storage_ != nullptr);
        sync::oneshot_close(*storage_->sync_state);
    }

    [[nodiscard]] inline bool closed() const noexcept {
        MTHREAD_REQUIRE(storage_ != nullptr);
        return sync::oneshot_is_closed(*storage_->sync_state);
    }

private:
    friend class oneshot<T>;

    explicit inline oneshot_sender(std::shared_ptr<sync::oneshot_storage<T>> storage) noexcept
        : storage_(std::move(storage)) {}

    std::shared_ptr<sync::oneshot_storage<T>> storage_;
};

template <typename T>
    requires std::move_constructible<T>
class oneshot_receiver {
public:
    inline ~oneshot_receiver() noexcept {
        if (storage_) {
            sync::oneshot_close(*storage_->sync_state);
        }
    }

    oneshot_receiver(const oneshot_receiver&) = delete;
    oneshot_receiver& operator=(const oneshot_receiver&) = delete;

    inline oneshot_receiver(oneshot_receiver&&) noexcept = default;
    inline oneshot_receiver& operator=(oneshot_receiver&& other) noexcept {
        if (this != &other) {
            if (storage_) {
                sync::oneshot_close(*storage_->sync_state);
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
        auto r = sync::oneshot_try_begin_take(*storage_->sync_state);
        if (!r) {
            if (r.error() != errc::would_block) {
                return fail(r.error());
            }
            r = sync::oneshot_wait_take(*storage_->sync_state, d, tok);
            if (!r) {
                return fail(r.error());
            }
        }
        if (!storage_->value.has_value()) {
            return fail(errc::misuse);
        }
        T out = std::move(*storage_->value);
        storage_->value.reset();
        return ok(std::move(out));
    }

    [[nodiscard]] inline result<T> try_get() {
        MTHREAD_REQUIRE(storage_ != nullptr);
        auto r = sync::oneshot_try_begin_take(*storage_->sync_state);
        if (!r) {
            return fail(r.error());
        }
        if (!storage_->value.has_value()) {
            return fail(errc::misuse);
        }
        T out = std::move(*storage_->value);
        storage_->value.reset();
        return ok(std::move(out));
    }

    inline void close() noexcept {
        MTHREAD_REQUIRE(storage_ != nullptr);
        sync::oneshot_close(*storage_->sync_state);
    }

    [[nodiscard]] inline bool closed() const noexcept {
        MTHREAD_REQUIRE(storage_ != nullptr);
        return sync::oneshot_is_closed(*storage_->sync_state);
    }

private:
    friend class oneshot<T>;

    explicit inline oneshot_receiver(std::shared_ptr<sync::oneshot_storage<T>> storage) noexcept
        : storage_(std::move(storage)) {}

    std::shared_ptr<sync::oneshot_storage<T>> storage_;
};

template <typename T>
    requires std::move_constructible<T>
class oneshot {
public:
    [[nodiscard]] static inline result<std::pair<oneshot_sender<T>, oneshot_receiver<T>>> create() {
        auto storage = std::make_shared<sync::oneshot_storage<T>>();
        return ok(std::pair<oneshot_sender<T>, oneshot_receiver<T>>{
            oneshot_sender<T>{storage}, oneshot_receiver<T>{std::move(storage)}});
    }
};

} // namespace mthread
