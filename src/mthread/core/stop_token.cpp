module;
#include <mthread/macros.hpp>

module mthread.core;

import std;

namespace mthread {

inplace_stop_source::~inplace_stop_source() noexcept {
    MTHREAD_ASSERT(callbacks_ == nullptr);
}

bool inplace_stop_source::request_stop() noexcept {
    if (!try_lock_unless_stop_requested(true)) {
        return false;
    }
    notify_thread_ = std::this_thread::get_id();
    while (callbacks_ != nullptr) {
        auto* cb = callbacks_;
        callbacks_ = cb->next;
        if (callbacks_ != nullptr) {
            callbacks_->prev = nullptr;
        }
        cb->prev = nullptr;
        cb->next = nullptr;

        bool removed = false;
        cb->removed_during_callback = &removed;
        executing_cb_ = cb;
        unlock();

        cb->execute(cb);

        lock();
        executing_cb_ = nullptr;
        if (!removed) {
            cb->removed_during_callback = nullptr;
        }
    }
    notify_thread_ = {};
    unlock();
    return true;
}

void inplace_stop_source::lock() const noexcept {
    core::detail::spin_backoff backoff;
    auto old = state_.load(std::memory_order_relaxed);
    while (!state_.compare_exchange_weak(old, static_cast<std::uint8_t>(old | locked_flag),
                                         std::memory_order_acquire, std::memory_order_relaxed)) {
        while ((old & locked_flag) != 0) {
            backoff.wait();
            old = state_.load(std::memory_order_relaxed);
        }
    }
}

void inplace_stop_source::unlock() const noexcept {
    state_.fetch_and(static_cast<std::uint8_t>(~locked_flag), std::memory_order_release);
}

bool inplace_stop_source::try_lock_unless_stop_requested(bool set_stop) const noexcept {
    core::detail::spin_backoff backoff;
    auto old = state_.load(std::memory_order_relaxed);
    for (;;) {
        if ((old & stop_requested_flag) != 0) {
            return false;
        }
        if ((old & locked_flag) != 0) {
            backoff.wait();
            old = state_.load(std::memory_order_relaxed);
            continue;
        }
        const auto next =
            static_cast<std::uint8_t>(old | locked_flag | (set_stop ? stop_requested_flag : 0));
        if (state_.compare_exchange_weak(old, next, std::memory_order_acq_rel,
                                         std::memory_order_relaxed)) {
            return true;
        }
    }
}

bool inplace_stop_source::try_add_callback(
    core::detail::inplace_stop_callback_base* cb) const noexcept {
    if (!try_lock_unless_stop_requested(false)) {
        return false;
    }
    cb->next = callbacks_;
    cb->prev = nullptr;
    if (callbacks_ != nullptr) {
        callbacks_->prev = cb;
    }
    callbacks_ = cb;
    unlock();
    return true;
}

void inplace_stop_source::remove_callback(
    core::detail::inplace_stop_callback_base* cb) const noexcept {
    lock();
    if (cb->prev != nullptr) {
        cb->prev->next = cb->next;
    } else if (callbacks_ == cb) {
        callbacks_ = cb->next;
    }
    if (cb->next != nullptr) {
        cb->next->prev = cb->prev;
    }
    cb->prev = nullptr;
    cb->next = nullptr;

    if (executing_cb_ == cb) {
        if (notify_thread_ == std::this_thread::get_id()) {
            if (cb->removed_during_callback != nullptr) {
                *cb->removed_during_callback = true;
            }
        } else {
            core::detail::spin_backoff backoff;
            while (executing_cb_ == cb) {
                unlock();
                backoff.wait();
                lock();
            }
        }
    }
    unlock();
}

} // namespace mthread
