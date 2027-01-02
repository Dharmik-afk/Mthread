module;
#include <mthread/macros.hpp>

module mthread.coro;

import std;

namespace mthread::coro_detail {

namespace {

struct timer_entry {
    time_point when{};
    std::uint64_t seq{0};
    void (*fn)(void*, bool) noexcept {nullptr};
    void* arg{nullptr};

    [[nodiscard]] bool operator>(const timer_entry& other) const noexcept {
        return when > other.when || (when == other.when && seq > other.seq);
    }
};

struct standalone_timer_driver {
    std::mutex mtx;
    std::condition_variable cv;
    std::vector<timer_entry> heap;
    std::uint64_t next_seq{1};
    bool stopping{false};
    bool started{false};
    std::thread worker;

    inline ~standalone_timer_driver() noexcept {
#if defined(_WIN32)
        // Avoid joining the singleton thread inside DllMain / static teardown on Windows
        // (loader-lock deadlock under BUILD_SHARED_LIBS=ON).
        std::vector<timer_entry> dropped;
        {
            std::scoped_lock lk(mtx);
            stopping = true;
            dropped.swap(heap);
        }
        cv.notify_all();
        if (worker.joinable()) {
            worker.detach();
        }
        for (const auto& entry : dropped) {
            if (entry.fn != nullptr) {
                entry.fn(entry.arg, true);
            }
        }
#else
        {
            std::scoped_lock lk(mtx);
            stopping = true;
        }
        cv.notify_all();
        if (worker.joinable()) {
            worker.join();
        }
        std::vector<timer_entry> dropped;
        {
            std::scoped_lock lk(mtx);
            dropped.swap(heap);
        }
        for (const auto& entry : dropped) {
            if (entry.fn != nullptr) {
                entry.fn(entry.arg, true);
            }
        }
#endif
    }

    inline void run() noexcept {
        for (;;) {
            timer_entry ready{};
            {
                std::unique_lock lk(mtx);
                while (heap.empty() && !stopping) {
                    cv.wait(lk);
                }
                if (stopping) {
                    return;
                }
                const auto now = clock::now();
                const auto due = heap.front().when;
                if (due > now) {
                    // Cap sleep slice to <= 24h to avoid Android Bionic pthread_cond_timedwait
                    // EINVAL.
                    const auto slice = std::min(due - now, duration{std::chrono::hours{24}});
                    (void)cv.wait_for(lk, slice);
                    continue;
                }
                std::ranges::pop_heap(heap, std::greater<>{});
                ready = heap.back();
                heap.pop_back();
            }
            if (ready.fn != nullptr) {
                ready.fn(ready.arg, false);
            }
        }
    }

    [[nodiscard]] inline result<void> schedule(time_point when, void (*fn)(void*, bool) noexcept,
                                               void* arg) noexcept {
#if !MTHREAD_NO_EXCEPTIONS
        try {
#endif
            std::scoped_lock lk(mtx);
            if (stopping) {
                return fail(errc::closed);
            }
            if (!started) {
                worker = std::thread([this]() noexcept { run(); });
                started = true;
            }
            const bool new_earliest = heap.empty() || when < heap.front().when;
            heap.push_back(timer_entry{
                .when = when,
                .seq = next_seq++,
                .fn = fn,
                .arg = arg,
            });
            std::ranges::push_heap(heap, std::greater<>{});
            if (new_earliest) {
                cv.notify_one();
            }
            return ok();
#if !MTHREAD_NO_EXCEPTIONS
        } catch (...) {
            return fail(errc::resource_exhausted);
        }
#endif
    }
};

standalone_timer_driver& timer_driver() noexcept {
    static standalone_timer_driver driver;
    return driver;
}

} // namespace

result<void> schedule_standalone_timer(time_point when, void (*fn)(void*, bool) noexcept,
                                       void* arg) noexcept {
    return timer_driver().schedule(when, fn, arg);
}

} // namespace mthread::coro_detail
