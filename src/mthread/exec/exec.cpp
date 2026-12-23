module;
#include <mthread/macros.hpp>

module mthread.exec;

import std;

namespace mthread::exec::detail {

namespace {

struct work_item {
    priority prio{priority::normal};
    std::uint64_t seq{0};
    time_point enqueued_at{};
    std::shared_ptr<task_shared_base> shared;
    std::shared_ptr<task_handle_lifetime> pool_handle;
    core::detail::unique_fn<bool() noexcept> run_once;
    std::optional<duration> repeat_interval{};
};

struct scheduled_item {
    time_point run_at{};
    std::uint64_t seq{0};
    work_item item;
};

struct scheduled_min_heap_cmp {
    [[nodiscard]] bool operator()(const scheduled_item& a, const scheduled_item& b) const noexcept {
        return a.run_at > b.run_at || (a.run_at == b.run_at && a.seq > b.seq);
    }
};

} // namespace

struct pool_shared {
    // Aging thresholds: promote low->normal after 100ms, normal->high after 250ms.
    static constexpr duration age_step_1 = std::chrono::milliseconds(100);
    static constexpr duration age_step_2 = std::chrono::milliseconds(250);

    std::mutex mtx;
    std::condition_variable cv;
    std::atomic<pool_state> atomic_state{pool_state::open};
    pool_state state{pool_state::open};
    bool stop_mode{false};
    std::uint64_t next_seq{1};

    std::vector<work_item> ready;
    std::vector<scheduled_item> scheduled;
    std::vector<std::shared_ptr<task_shared_base>> running_tasks;
    std::vector<std::thread> threads;
    std::vector<std::thread::id> worker_ids;

    [[nodiscard]] bool is_pool_thread_locked() const noexcept {
        const auto tid = std::this_thread::get_id();
        for (const auto id : worker_ids) {
            if (id == tid) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] static int effective_priority(const work_item& item, time_point now) noexcept {
        int p = static_cast<int>(item.prio);
        const auto waited = now - item.enqueued_at;
        if (waited >= age_step_2) {
            p = std::min(2, p + 2);
        } else if (waited >= age_step_1) {
            p = std::min(2, p + 1);
        }
        return p;
    }

    void promote_due_scheduled_locked(time_point now, std::vector<work_item>& discarded) {
        while (!scheduled.empty() && scheduled.front().run_at <= now) {
            std::ranges::pop_heap(scheduled, scheduled_min_heap_cmp{});
            auto w = std::move(scheduled.back().item);
            scheduled.pop_back();

            bool keep = false;
            {
                std::scoped_lock tlk(w.shared->mtx);
                if (w.shared->state == task_state::scheduled && !w.shared->stop_src.requested()) {
                    w.shared->state = task_state::queued;
                    keep = true;
                }
            }
            if (keep) {
                w.enqueued_at = now;
                ready.push_back(std::move(w));
            } else {
                discarded.push_back(std::move(w));
            }
        }
    }

    std::optional<work_item> pop_best_ready_locked(time_point now) {
        if (ready.empty()) {
            return std::nullopt;
        }
        auto best = ready.begin();
        int best_prio = effective_priority(*best, now);
        for (auto it = std::next(ready.begin()); it != ready.end(); ++it) {
            const int p = effective_priority(*it, now);
            if (p > best_prio || (p == best_prio && it->seq < best->seq)) {
                best = it;
                best_prio = p;
            }
        }
        work_item out = std::move(*best);
        if (best != std::prev(ready.end())) {
            *best = std::move(ready.back());
        }
        ready.pop_back();
        return out;
    }

    [[nodiscard]] std::optional<time_point> earliest_scheduled_locked() const noexcept {
        if (scheduled.empty()) {
            return std::nullopt;
        }
        return scheduled.front().run_at;
    }

    void worker_loop() noexcept {
#if !MTHREAD_NO_EXCEPTIONS
        try {
#endif
            std::vector<work_item> discarded;
            for (;;) {
                std::optional<work_item> current;
                {
                    std::unique_lock lk(mtx);
                    for (;;) {
                        const auto now = clock::now();
                        promote_due_scheduled_locked(now, discarded);
                        if (!discarded.empty()) {
                            // Drop discarded user closures outside pool mutex.
                            lk.unlock();
                            discarded.clear();
                            lk.lock();
                            continue;
                        }

                        if (stop_mode) {
                            return;
                        }
                        current = pop_best_ready_locked(now);
                        if (current) {
                            running_tasks.push_back(current->shared);
                            break;
                        }
                        if (state != pool_state::open && scheduled.empty()) {
                            return;
                        }
                        if (const auto next_due = earliest_scheduled_locked()) {
                            const auto capped_due = core::detail::saturating_deadline(
                                now, std::min(*next_due - now, duration{std::chrono::hours{24}}));
                            cv.wait_until(lk, capped_due);
                        } else {
                            cv.wait(lk);
                        }
                    }
                }

                bool should_run = false;
                {
                    std::scoped_lock tlk(current->shared->mtx);
                    if (current->shared->state == task_state::queued &&
                        !current->shared->stop_src.requested()) {
                        current->shared->state = task_state::running;
                        current->shared->running_thread = std::this_thread::get_id();
                        should_run = true;
                    } else if (!is_final(current->shared->state)) {
                        current->shared->state = task_state::cancelled;
                        current->shared->err = errc::cancelled;
                        current->shared->cv.notify_all();
                    }
                }

                const bool keep_repeating = should_run ? current->run_once() : false;

                {
                    std::scoped_lock lk(mtx);
                    std::erase(running_tasks, current->shared);

                    if (current->repeat_interval) {
                        bool reschedule = false;
                        {
                            std::scoped_lock tlk(current->shared->mtx);
                            if (keep_repeating && state == pool_state::open && !stop_mode &&
                                !current->shared->stop_src.requested() &&
                                current->shared->state == task_state::running) {
                                current->shared->running_thread = {};
                                current->shared->state = task_state::scheduled;
                                reschedule = true;
                            } else if (!is_final(current->shared->state)) {
                                current->shared->running_thread = {};
                                current->shared->state = task_state::cancelled;
                                current->shared->err = errc::cancelled;
                                current->shared->cv.notify_all();
                            }
                        }
                        if (reschedule) {
                            const auto next_time = core::detail::saturating_deadline(
                                clock::now(), *current->repeat_interval);
                            const auto seq = next_seq++;
                            current->seq = seq;
                            scheduled.push_back(scheduled_item{
                                .run_at = next_time, .seq = seq, .item = std::move(*current)});
                            std::ranges::push_heap(scheduled, scheduled_min_heap_cmp{});
                            cv.notify_all();
                        }
                    }
                }
            }
#if !MTHREAD_NO_EXCEPTIONS
        } catch (...) {
            std::abort();
        }
#endif
    }

    result<void> shutdown(bool immediate_stop, bool allow_worker_cleanup = false) {
        std::vector<std::thread> to_join;
        std::vector<work_item> cancelled_ready;
        std::vector<scheduled_item> cancelled_scheduled;
        std::vector<std::shared_ptr<task_shared_base>> to_cancel;
        bool is_initiator = false;

        {
            std::unique_lock lk(mtx);
            const bool on_worker = is_pool_thread_locked();
            if (on_worker && !allow_worker_cleanup) {
                return fail(errc::misuse);
            }
            if (state == pool_state::closed) {
                return ok();
            }
            if (state == pool_state::closing) {
                if (immediate_stop && !stop_mode) {
                    stop_mode = true;
                    cancelled_ready = std::move(ready);
                    ready.clear();
                    for (const auto& r : running_tasks) {
                        to_cancel.push_back(r);
                    }
                }
                if (on_worker) {
                    return ok();
                }
                lk.unlock();
                for (const auto& w : cancelled_ready) {
                    w.shared->request_stop();
                }
                cancelled_ready.clear();
                for (const auto& t : to_cancel) {
                    t->request_stop();
                }
                cv.notify_all();
                lk.lock();
                cv.wait(lk, [&] { return state == pool_state::closed; });
                return ok();
            }

            is_initiator = true;
            state = pool_state::closing;
            atomic_state.store(pool_state::closing, std::memory_order_release);

            if (immediate_stop) {
                stop_mode = true;
                cancelled_ready = std::move(ready);
                ready.clear();
                for (const auto& r : running_tasks) {
                    to_cancel.push_back(r);
                }
            }

            // Queued repeating tasks must not start another run after close().
            for (const auto& w : ready) {
                if (w.repeat_interval) {
                    to_cancel.push_back(w.shared);
                }
            }

            cancelled_scheduled = std::move(scheduled);
            scheduled.clear();
            for (const auto& r : running_tasks) {
                if (r->is_repeating) {
                    to_cancel.push_back(r);
                }
            }
            to_join = std::move(threads);
            threads.clear();
        }

        // Cancel tasks and destroy dropped work_items outside pool mutex.
        for (const auto& w : cancelled_ready) {
            w.shared->request_stop();
        }
        cancelled_ready.clear();

        for (const auto& s : cancelled_scheduled) {
            s.item.shared->request_stop();
        }
        cancelled_scheduled.clear();

        for (const auto& t : to_cancel) {
            t->request_stop();
        }
        cv.notify_all();

        if (is_initiator) {
            const auto me = std::this_thread::get_id();
            for (auto& t : to_join) {
                if (t.joinable()) {
                    if (t.get_id() == me) {
                        t.detach();
                    } else {
                        t.join();
                    }
                }
            }
            {
                std::scoped_lock lk(mtx);
                state = pool_state::closed;
                atomic_state.store(pool_state::closed, std::memory_order_release);
            }
            cv.notify_all();
        }
        return ok();
    }
};

struct pool_lifetime {
    std::shared_ptr<pool_shared> shared;

    explicit pool_lifetime(std::shared_ptr<pool_shared> s) noexcept : shared(std::move(s)) {}

    ~pool_lifetime() noexcept {
        if (shared) {
#if !MTHREAD_NO_EXCEPTIONS
            try {
                (void)shared->shutdown(false, true);
            } catch (...) {
                std::abort();
            }
#else
            (void)shared->shutdown(false, true);
#endif
        }
    }

    pool_lifetime(const pool_lifetime&) = delete;
    pool_lifetime& operator=(const pool_lifetime&) = delete;
    pool_lifetime(pool_lifetime&&) = delete;
    pool_lifetime& operator=(pool_lifetime&&) = delete;
};

int exec_abi_version() noexcept {
    return (MTHREAD_VERSION_MAJOR * 10000) + (MTHREAD_VERSION_MINOR * 100) + MTHREAD_VERSION_PATCH;
}

task_shared_base::~task_shared_base() {
    if (owned_thread.joinable()) {
        if (owned_thread.get_id() == std::this_thread::get_id()) {
            owned_thread.detach();
        } else {
            owned_thread.join();
        }
    }
}

task_state task_shared_base::snapshot_state() noexcept {
    std::scoped_lock lk(mtx);
    return state;
}

void task_shared_base::request_stop() noexcept {
    {
        std::scoped_lock lk(mtx);
        if (is_final(state)) {
            return;
        }
        if (state == task_state::scheduled || state == task_state::queued) {
            state = task_state::cancelled;
            err = errc::cancelled;
        }
    }
    stop_src.request_stop();
    cv.notify_all();
}

void task_shared_base::stop_and_wait_on_release() noexcept {
    request_stop();
    std::unique_lock lk(mtx);
    if (running_thread == std::this_thread::get_id()) {
        return;
    }
    cv.wait(lk, [&] { return is_final(state); });
    // A final state does not mean the thread has exited: it may still be destroying
    // the callable and its captures. Join outside the mutex.
    if (owned_thread.joinable() && owned_thread.get_id() != std::this_thread::get_id()) {
        lk.unlock();
        owned_thread.join();
    }
}

void task_shared_base::finish_void() noexcept {
    {
        std::scoped_lock lk(mtx);
        state = task_state::done;
        running_thread = {};
    }
    cv.notify_all();
}

void task_shared_base::finish_error(error e) noexcept {
    {
        std::scoped_lock lk(mtx);
        err = e;
        state = (e == errc::cancelled) ? task_state::cancelled : task_state::failed;
        running_thread = {};
    }
    cv.notify_all();
}

bool is_pool_open(const pool_shared& pool) noexcept {
    return pool.atomic_state.load(std::memory_order_acquire) == pool_state::open;
}

result<void> enqueue_ready(const std::shared_ptr<pool_shared>& pool, priority prio,
                           time_point enqueued_at, std::shared_ptr<task_shared_base> task_shared,
                           std::shared_ptr<task_handle_lifetime> pool_handle,
                           core::detail::unique_fn<bool() noexcept> run_once) {
    if (!pool) {
        return fail(errc::closed);
    }
    work_item item{
        .prio = prio,
        .seq = 0,
        .enqueued_at = enqueued_at,
        .shared = std::move(task_shared),
        .pool_handle = std::move(pool_handle),
        .run_once = std::move(run_once),
        .repeat_interval = std::nullopt,
    };

    {
        std::scoped_lock lk(pool->mtx);
        if (pool->state != pool_state::open) {
            std::scoped_lock tlk(item.shared->mtx);
            item.shared->state = task_state::cancelled;
            item.shared->err = errc::cancelled;
            return fail(errc::closed);
        }
        item.seq = pool->next_seq++;
        pool->ready.push_back(std::move(item));
    }
    pool->cv.notify_one();
    return ok();
}

result<void> enqueue_scheduled(const std::shared_ptr<pool_shared>& pool, time_point run_at,
                               time_point enqueued_at,
                               std::shared_ptr<task_shared_base> task_shared,
                               std::shared_ptr<task_handle_lifetime> pool_handle,
                               core::detail::unique_fn<bool() noexcept> run_once) {
    if (!pool) {
        return fail(errc::closed);
    }
    work_item item{
        .prio = priority::normal,
        .seq = 0,
        .enqueued_at = enqueued_at,
        .shared = std::move(task_shared),
        .pool_handle = std::move(pool_handle),
        .run_once = std::move(run_once),
        .repeat_interval = std::nullopt,
    };

    {
        std::scoped_lock lk(pool->mtx);
        if (pool->state != pool_state::open) {
            std::scoped_lock tlk(item.shared->mtx);
            item.shared->state = task_state::cancelled;
            item.shared->err = errc::cancelled;
            return fail(errc::closed);
        }
        const auto seq = pool->next_seq++;
        item.seq = seq;
        pool->scheduled.push_back(
            scheduled_item{.run_at = run_at, .seq = seq, .item = std::move(item)});
        std::ranges::push_heap(pool->scheduled, scheduled_min_heap_cmp{});
    }
    pool->cv.notify_all();
    return ok();
}

result<void> enqueue_repeating(const std::shared_ptr<pool_shared>& pool, duration interval,
                               time_point enqueued_at,
                               std::shared_ptr<task_shared_base> task_shared,
                               std::shared_ptr<task_handle_lifetime> pool_handle,
                               core::detail::unique_fn<bool() noexcept> run_once) {
    if (!pool) {
        return fail(errc::closed);
    }
    work_item item{
        .prio = priority::normal,
        .seq = 0,
        .enqueued_at = enqueued_at,
        .shared = std::move(task_shared),
        .pool_handle = std::move(pool_handle),
        .run_once = std::move(run_once),
        .repeat_interval = interval,
    };

    {
        std::scoped_lock lk(pool->mtx);
        if (pool->state != pool_state::open) {
            std::scoped_lock tlk(item.shared->mtx);
            item.shared->state = task_state::cancelled;
            item.shared->err = errc::cancelled;
            return fail(errc::closed);
        }
        item.seq = pool->next_seq++;
        pool->ready.push_back(std::move(item));
    }
    pool->cv.notify_one();
    return ok();
}

} // namespace mthread::exec::detail

namespace mthread {

pool_state worker_pool::state() const noexcept {
    if (!shared_) {
        return pool_state::closed;
    }
    std::scoped_lock lk(shared_->mtx);
    return shared_->state;
}

result<void> worker_pool::close() const {
    if (!shared_) {
        return ok();
    }
    return shared_->shutdown(false);
}

result<void> worker_pool::stop() const {
    if (!shared_) {
        return ok();
    }
    return shared_->shutdown(true);
}

result<worker_pool> workers(std::size_t count) {
    if (count < 1) {
        return fail(errc::invalid_argument);
    }
    auto shared = std::make_shared<exec::detail::pool_shared>();
    bool spawn_failed = false;
    {
        std::scoped_lock lk(shared->mtx);
        shared->threads.reserve(count);
        shared->worker_ids.reserve(count);
#if !MTHREAD_NO_EXCEPTIONS
        try {
#endif
            for (std::size_t i = 0; i < count; ++i) {
                shared->threads.emplace_back([shared]() noexcept { shared->worker_loop(); });
                shared->worker_ids.push_back(shared->threads.back().get_id());
            }
#if !MTHREAD_NO_EXCEPTIONS
        } catch (...) {
            spawn_failed = true;
        }
#endif
    }
    if (spawn_failed) {
        (void)shared->shutdown(true);
        return fail(errc::misuse);
    }
    auto lifetime = std::make_shared<exec::detail::pool_lifetime>(shared);
    return ok(worker_pool{std::move(shared), std::move(lifetime)});
}

} // namespace mthread
