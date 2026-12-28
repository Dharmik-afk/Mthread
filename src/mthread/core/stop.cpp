module;
#include <mthread/macros.hpp>

module mthread.core;

import std;
import mthread.fn;

namespace mthread::core {

struct stop_callback_node {
    std::uint64_t id{0};
    fn::unique_fn<void() noexcept> fn{};
};

struct stop_state {
    std::mutex mtx;
    std::condition_variable cv;
    bool requested{false};
    std::uint64_t next_id{1};
    std::deque<stop_callback_node> callbacks;
    stop_waiter* waiter_head{nullptr};
    stop_waiter* waiter_tail{nullptr};
    stop_waiter* running_waiter{nullptr};
    std::vector<std::weak_ptr<stop_state>> linked_children;
    std::uint64_t running_id{0};
    std::thread::id runner_thread{};

    [[nodiscard]] bool is_requested() noexcept {
        std::scoped_lock lk(mtx);
        return requested;
    }

    bool request_stop() noexcept {
        std::vector<std::weak_ptr<stop_state>> children;
        std::unique_lock lk(mtx);
        if (requested) {
            return false;
        }
        requested = true;
        children = std::move(linked_children);
        runner_thread = std::this_thread::get_id();
        cv.notify_all();

        while (!callbacks.empty()) {
            auto node = std::move(callbacks.front());
            callbacks.pop_front();
            running_id = node.id;
            lk.unlock();

            if (node.fn) {
                node.fn();
            }

            lk.lock();
            running_id = 0;
            cv.notify_all();
        }

        while (waiter_head != nullptr) {
            stop_waiter* w = waiter_head;
            waiter_head = w->next;
            if (waiter_head != nullptr) {
                waiter_head->prev = nullptr;
            } else {
                waiter_tail = nullptr;
            }
            w->prev = nullptr;
            w->next = nullptr;
            w->registered = false;
            const auto cb = w->callback;
            running_waiter = w;
            lk.unlock();

            if (cb != nullptr) {
                // Never dereference w after cb returns (callback may destroy owning frame).
                cb(w);
            }

            lk.lock();
            running_waiter = nullptr;
            cv.notify_all();
        }

        runner_thread = {};
        cv.notify_all();
        lk.unlock();

        for (const auto& weak : children) {
            if (auto child = weak.lock()) {
                (void)child->request_stop();
            }
        }
        return true;
    }

    bool register_waiter(stop_waiter& node) noexcept {
        std::scoped_lock lk(mtx);
        if (requested) {
            return false;
        }
        MTHREAD_REQUIRE(!node.registered);
        node.prev = waiter_tail;
        node.next = nullptr;
        if (waiter_tail != nullptr) {
            waiter_tail->next = &node;
        } else {
            waiter_head = &node;
        }
        waiter_tail = &node;
        node.registered = true;
        return true;
    }

    void unregister_waiter(stop_waiter& node) noexcept {
        std::unique_lock lk(mtx);
        if (node.registered) {
            if (node.prev != nullptr) {
                node.prev->next = node.next;
            } else {
                waiter_head = node.next;
            }
            if (node.next != nullptr) {
                node.next->prev = node.prev;
            } else {
                waiter_tail = node.prev;
            }
            node.prev = nullptr;
            node.next = nullptr;
            node.registered = false;
            return;
        }
        if (running_waiter == &node && runner_thread != std::this_thread::get_id()) {
            cv.wait(lk, [&] { return running_waiter != &node; });
        }
    }

    std::uint64_t register_callback(fn::unique_fn<void() noexcept> fn) {
        {
            std::scoped_lock lk(mtx);
            if (!requested) {
                const std::uint64_t id = next_id++;
                callbacks.push_back(stop_callback_node{.id = id, .fn = std::move(fn)});
                return id;
            }
        }
        if (fn) {
            fn();
        }
        return 0;
    }

    void unregister_callback(std::uint64_t id) noexcept {
        if (id == 0) {
            return;
        }
        std::unique_lock lk(mtx);
        for (auto it = callbacks.begin(); it != callbacks.end(); ++it) {
            if (it->id == id) {
                callbacks.erase(it);
                return;
            }
        }
        if (running_id == id && runner_thread != std::this_thread::get_id()) {
            cv.wait(lk, [&] { return running_id != id; });
        }
    }

    [[nodiscard]] bool sleep_until(time_point when) noexcept {
        std::unique_lock lk(mtx);
        while (!requested) {
            if (when == time_point::max()) {
                cv.wait(lk);
                continue;
            }
            const auto now = clock::now();
            if (now >= when) {
                break;
            }
            const auto slice = std::min(when - now, duration{std::chrono::hours{24}});
            (void)cv.wait_until(lk, now + slice, [&] { return requested; });
        }
        return !requested;
    }
};

std::uint64_t register_stop_callback(const std::shared_ptr<stop_state>& state,
                                     fn::unique_fn<void() noexcept> fn) {
    if (!state) {
        return 0;
    }
    return state->register_callback(std::move(fn));
}

} // namespace mthread::core

namespace mthread {

bool register_stop_waiter(const stop_token& tok, stop_waiter& node) noexcept {
    if (!tok.state_) {
        return false;
    }
    return tok.state_->register_waiter(node);
}

void unregister_stop_waiter(const stop_token& tok, stop_waiter& node) noexcept {
    if (!tok.state_) {
        return;
    }
    tok.state_->unregister_waiter(node);
}

void stop_hook::remove() noexcept {
    if (state_ && id_ != 0) {
        const auto id = std::exchange(id_, 0);
        const auto state = std::move(state_);
        state->unregister_callback(id);
    }
}

bool stop_token::requested() const noexcept {
    return state_ ? state_->is_requested() : false;
}

bool stop_token::sleep(deadline d) const noexcept {
    if (!state_) {
        for (;;) {
            const auto now = clock::now();
            if (now >= d.when()) {
                break;
            }
            const auto slice = (d.when() == time_point::max())
                                   ? duration{std::chrono::hours{24}}
                                   : std::min(d.when() - now, duration{std::chrono::hours{24}});
            std::this_thread::sleep_for(slice);
        }
        return true;
    }
    return state_->sleep_until(d.when());
}

stop_source::stop_source() : state_(std::make_shared<core::stop_state>()) {}

bool stop_source::request_stop() noexcept {
    return state_ ? state_->request_stop() : false;
}

bool stop_source::stop_requested() const noexcept {
    return state_ ? state_->is_requested() : false;
}

void stop_source::link(const stop_token& parent) const {
    if (!state_ || !parent.state_ || state_ == parent.state_ || state_->is_requested()) {
        return;
    }
    bool trigger_now = false;
    {
        std::scoped_lock lk(parent.state_->mtx);
        if (parent.state_->requested) {
            trigger_now = true;
        } else {
            std::erase_if(parent.state_->linked_children,
                          [](const std::weak_ptr<core::stop_state>& w) { return w.expired(); });
            const bool already_linked = std::ranges::any_of(
                parent.state_->linked_children, [&](const std::weak_ptr<core::stop_state>& w) {
                    return !w.owner_before(state_) && !state_.owner_before(w);
                });
            if (!already_linked) {
                parent.state_->linked_children.emplace_back(state_);
            }
        }
    }
    if (trigger_now) {
        (void)state_->request_stop();
    }
}

} // namespace mthread
