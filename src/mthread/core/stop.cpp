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
    // mthread-packed-atomics: control-block strong/weak refcounts share one cache line.
    std::atomic<std::size_t> strong{1};
    // +1 implicit weak reference held while strong > 0.
    std::atomic<std::size_t> weak{1};
    std::atomic<bool> requested{false};
    std::mutex mtx;
    std::condition_variable cv;
    std::uint64_t next_id{1};
    std::deque<stop_callback_node> callbacks;
    stop_waiter* waiter_head{nullptr};
    stop_waiter* waiter_tail{nullptr};
    stop_waiter* running_waiter{nullptr};
    std::vector<stop_state*> linked_children;
    std::uint64_t running_id{0};
    std::thread::id runner_thread{};

    [[nodiscard]] bool is_requested() const noexcept {
        return requested.load(std::memory_order_acquire);
    }

    bool request_stop() noexcept {
        std::vector<stop_state*> children;
        std::unique_lock lk(mtx);
        if (requested.load(std::memory_order_relaxed)) {
            return false;
        }
        requested.store(true, std::memory_order_release);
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
                // Destroy captured payload off-lock so dtors may safely call requested()/remove().
                node.fn.reset();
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

        for (stop_state* child : children) {
            if (lock_weak(child)) {
                (void)child->request_stop();
                release_strong(child);
            }
            release_weak(child);
        }
        return true;
    }

    static void retain_weak(stop_state* state) noexcept {
        state->weak.fetch_add(1, std::memory_order_relaxed);
    }

    static void release_weak(stop_state* state) noexcept {
        if (state->weak.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            delete state;
        }
    }

    static void retain_strong(stop_state* state) noexcept {
        state->strong.fetch_add(1, std::memory_order_relaxed);
    }

    static bool lock_weak(stop_state* state) noexcept {
        std::size_t cur = state->strong.load(std::memory_order_acquire);
        while (cur != 0) {
            if (state->strong.compare_exchange_weak(cur, cur + 1, std::memory_order_acq_rel,
                                                    std::memory_order_acquire)) {
                return true;
            }
        }
        return false;
    }

    static void release_strong(stop_state* state) noexcept {
        if (state->strong.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            std::vector<stop_state*> children;
            std::deque<stop_callback_node> cbs;
            {
                std::scoped_lock lk(state->mtx);
                children.swap(state->linked_children);
                cbs.swap(state->callbacks);
            }
            for (stop_state* child : children) {
                release_weak(child);
            }
            cbs.clear();
            release_weak(state);
        }
    }

    bool register_waiter(stop_waiter& node) noexcept {
        MTHREAD_REQUIRE(node.callback != nullptr);
        std::scoped_lock lk(mtx);
        if (requested.load(std::memory_order_relaxed)) {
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
        if (!fn) {
            return 0;
        }
        {
            std::scoped_lock lk(mtx);
            if (!requested.load(std::memory_order_relaxed)) {
                const std::uint64_t id = next_id++;
                callbacks.push_back(stop_callback_node{.id = id, .fn = std::move(fn)});
                return id;
            }
        }
        fn();
        return 0;
    }

    void unregister_callback(std::uint64_t id) noexcept {
        if (id == 0) {
            return;
        }
        fn::unique_fn<void() noexcept> doomed{};
        std::unique_lock lk(mtx);
        for (auto it = callbacks.begin(); it != callbacks.end(); ++it) {
            if (it->id == id) {
                doomed = std::move(it->fn);
                callbacks.erase(it);
                lk.unlock();
                return;
            }
        }
        if (running_id == id && runner_thread != std::this_thread::get_id()) {
            cv.wait(lk, [&] { return running_id != id; });
        }
    }

    [[nodiscard]] bool sleep_until(time_point when) noexcept {
        std::unique_lock lk(mtx);
        while (!requested.load(std::memory_order_relaxed)) {
            if (when == time_point::max()) {
                cv.wait(lk);
                continue;
            }
            const auto now = clock::now();
            if (now >= when) {
                break;
            }
            const auto slice = std::min(when - now, duration{std::chrono::hours{24}});
            (void)cv.wait_until(lk, now + slice,
                                [&] { return requested.load(std::memory_order_relaxed); });
        }
        return !requested.load(std::memory_order_relaxed);
    }
};

stop_state* make_stop_state() {
    return new stop_state{};
}

void retain_stop_state(stop_state* state) noexcept {
    stop_state::retain_strong(state);
}

void release_stop_state(stop_state* state) noexcept {
    stop_state::release_strong(state);
}

std::uint64_t register_stop_callback(stop_state* state, fn::unique_fn<void() noexcept> fn) {
    if (state == nullptr) {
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
    return tok.state_.get()->register_waiter(node);
}

void unregister_stop_waiter(const stop_token& tok, stop_waiter& node) noexcept {
    if (!tok.state_) {
        return;
    }
    tok.state_.get()->unregister_waiter(node);
}

void stop_hook::remove() noexcept {
    if (state_ && id_ != 0) {
        const auto id = std::exchange(id_, 0);
        auto state = std::move(state_);
        state.get()->unregister_callback(id);
    }
}

bool stop_token::requested() const noexcept {
    return state_ ? state_.get()->is_requested() : false;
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
    return state_.get()->sleep_until(d.when());
}

stop_source::stop_source() : state_(core::make_stop_state()) {}

bool stop_source::request_stop() noexcept {
    return state_ ? state_.get()->request_stop() : false;
}

bool stop_source::stop_requested() const noexcept {
    return state_ ? state_.get()->is_requested() : false;
}

void stop_source::link(const stop_token& parent) const {
    if (!state_ || !parent.state_ || state_ == parent.state_ || state_.get()->is_requested()) {
        return;
    }
    core::stop_state* child = state_.get();
    bool trigger_now = false;
    {
        std::scoped_lock lk(parent.state_.get()->mtx);
        if (parent.state_.get()->requested.load(std::memory_order_relaxed)) {
            trigger_now = true;
        } else {
            auto& vec = parent.state_.get()->linked_children;
            std::size_t write = 0;
            bool already_linked = false;
            for (std::size_t i = 0; i < vec.size(); ++i) {
                core::stop_state* w = vec[i];
                if (w->strong.load(std::memory_order_acquire) == 0) {
                    core::stop_state::release_weak(w);
                    continue;
                }
                if (w == child) {
                    already_linked = true;
                }
                vec[write++] = w;
            }
            vec.resize(write);
            if (!already_linked) {
                vec.push_back(child);
                core::stop_state::retain_weak(child);
            }
        }
    }
    if (trigger_now) {
        (void)child->request_stop();
    }
}

} // namespace mthread
