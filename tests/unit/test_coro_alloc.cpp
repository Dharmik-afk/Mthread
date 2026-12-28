#include <mthread/macros.hpp>

import std;
import mthread;

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) ||                         \
    __has_feature(memory_sanitizer)
#define MTHREAD_ALLOC_HAS_SANITIZER 1
#endif
#endif

#if !defined(MTHREAD_ALLOC_HAS_SANITIZER) &&                                                       \
    (defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__))
#define MTHREAD_ALLOC_HAS_SANITIZER 1
#endif

#if MTHREAD_ENABLE_CORO && !defined(MTHREAD_ALLOC_HAS_SANITIZER)

namespace {

std::atomic<bool> g_counting{false};
std::atomic<std::size_t> g_allocs{0};

void* count_malloc(std::size_t n) noexcept {
    if (g_counting.load(std::memory_order_relaxed)) {
        g_allocs.fetch_add(1, std::memory_order_relaxed);
    }
    return std::malloc(n == 0 ? 1 : n);
}

struct scoped_alloc_check {
    std::string_view label;
    explicit scoped_alloc_check(std::string_view name) noexcept : label(name) {
        g_allocs.store(0, std::memory_order_relaxed);
        g_counting.store(true, std::memory_order_release);
    }
    ~scoped_alloc_check() noexcept {
        g_counting.store(false, std::memory_order_release);
        const std::size_t n = g_allocs.load(std::memory_order_acquire);
        if (n != 0) {
#if !MTHREAD_NO_EXCEPTIONS
            try {
                std::println(std::cerr, "FAIL: {} performed {} unexpected heap allocation(s)",
                             label, n);
            } catch (...) {
                std::abort();
            }
#else
            std::println(std::cerr, "FAIL: {} performed {} unexpected heap allocation(s)", label,
                         n);
#endif
            std::abort();
        }
    }
};

} // namespace

void* operator new(std::size_t n) {
    return count_malloc(n);
}
void* operator new[](std::size_t n) {
    return count_malloc(n);
}
void* operator new(std::size_t n, const std::nothrow_t&) noexcept {
    return count_malloc(n);
}
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept {
    return count_malloc(n);
}
void operator delete(void* p) noexcept {
    std::free(p);
}
void operator delete[](void* p) noexcept {
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept {
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept {
    std::free(p);
}

// NOLINTNEXTLINE(bugprone-exception-escape) -- standalone zero-alloc assertion binary
int main() {
    // 1. Contended async_lock handoff (with stop_token via intrusive stop_waiter).
    {
        mthread::async_lock lk;
        mthread::stop_source stop_src;
        auto holder = lk.try_hold();
        MTHREAD_REQUIRE(holder.has_value());

        int acquired = 0;
        auto waiter = [&](mthread::stop_token tok) -> mthread::co_task<void> {
            auto g = co_await lk.hold(tok);
            if (g) {
                ++acquired;
            }
            co_return mthread::ok();
        };
        auto c = waiter(stop_src.token());
        auto h = c.release_handle();
        {
            scoped_alloc_check chk{"async_lock contended handoff + stop_token"};
            h.resume();        // suspends on lk with stop_waiter (0 allocs)
            holder->release(); // transfers ownership & resumes h inline (0 allocs)
        }
        MTHREAD_REQUIRE(acquired == 1);
        h.destroy();
    }

    // 2. Contended async_limit handoff.
    {
        mthread::async_limit lim{1};
        auto holder = lim.try_hold();
        MTHREAD_REQUIRE(holder.has_value());

        int acquired = 0;
        auto waiter = [&]() -> mthread::co_task<void> {
            auto g = co_await lim.hold();
            if (g) {
                ++acquired;
            }
            co_return mthread::ok();
        };
        auto c = waiter();
        auto h = c.release_handle();
        {
            scoped_alloc_check chk{"async_limit contended handoff"};
            h.resume();
            holder->release();
        }
        MTHREAD_REQUIRE(acquired == 1);
        h.destroy();
    }

    // 3. async_event wait/set + stop_waiter cancellation.
    {
        mthread::async_event ev;
        mthread::stop_source src;
        int got = 0;
        auto waiter = [&](mthread::stop_token tok) -> mthread::co_task<void> {
            auto r = co_await ev.await(tok);
            got = r.has_value() ? 1 : -1;
            co_return mthread::ok();
        };
        auto c = waiter(src.token());
        auto h = c.release_handle();
        {
            scoped_alloc_check chk{"async_event wait + stop_waiter cancel"};
            h.resume();
            (void)src.request_stop();
        }
        MTHREAD_REQUIRE(got == -1);
        h.destroy();
    }

    // 4. stream<int> contended put/get handoff.
    {
        mthread::stream<int> st{1};
        MTHREAD_REQUIRE(st.try_put(1).has_value());
        int received = 0;
        auto producer = [&]() -> mthread::co_task<void> {
            auto r = co_await st.put(42);
            MTHREAD_REQUIRE(r.has_value());
            co_return mthread::ok();
        };
        auto c = producer();
        auto h = c.release_handle();
        {
            scoped_alloc_check chk{"stream contended put/get handoff"};
            h.resume();
            auto first = st.try_get();
            MTHREAD_REQUIRE(first.has_value() && *first == 1);
            received = st.try_get().value();
        }
        MTHREAD_REQUIRE(received == 42);
        h.destroy();
    }

    // 5. strand intrusive queued handoff (non-allocating test scheduler).
    {
        struct inline_sched {
            std::array<std::pair<mthread::coro_scheduler::thunk_t, void*>, 8> q{};
            std::size_t q_count{0};
        };
        inline_sched is;
        mthread::coro_scheduler sched{
            .ctx = &is,
            .schedule = [](void* ctx, mthread::priority, mthread::coro_scheduler::thunk_t fn,
                           void* arg) noexcept -> mthread::result<void> {
                auto* s = static_cast<inline_sched*>(ctx);
                if (s->q_count >= s->q.size()) {
                    return mthread::fail(mthread::errc::resource_exhausted);
                }
                s->q[s->q_count++] = {fn, arg};
                return mthread::ok();
            },
            .schedule_at = nullptr,
            .in_scheduler = nullptr,
        };
        mthread::strand strand{sched, 8};
        int hits = 0;
        auto hop = [&]() -> mthread::co_task<void> {
            co_await strand.schedule();
            ++hits;
            co_return mthread::ok();
        };
        auto c1 = hop();
        auto c2 = hop();
        auto h1 = c1.release_handle();
        auto h2 = c2.release_handle();
        {
            scoped_alloc_check chk{"strand intrusive handoff"};
            h1.resume();
            h2.resume();
            while (is.q_count > 0) {
                auto [fn, arg] = is.q[--is.q_count];
                fn(arg, false);
            }
        }
        MTHREAD_REQUIRE(hits == 2);
        h1.destroy();
        h2.destroy();
    }

    // 6. Composed then + when_all + when_any pipeline execution after frame creation.
    {
        auto leaf = [](int v) -> mthread::co_task<int> { co_return mthread::ok(v); };
        auto pipe =
            mthread::then(mthread::when_all(leaf(20), leaf(22)),
                          [](std::tuple<int, int> t) { return std::get<0>(t) + std::get<1>(t); });
        auto h = pipe.release_handle();
        {
            scoped_alloc_check chk{"composed then(when_all(...)) execution"};
            h.resume();
        }
        MTHREAD_REQUIRE(h.promise().outcome.value() == 42);
        h.destroy();
    }

    std::println("coro_alloc: 0 unexpected heap allocations across 6 non-timed scenarios");
    return 0;
}

#else

int main() {
    std::println("coro_alloc: skipped (sanitizer active or MTHREAD_ENABLE_CORO=OFF)");
    return 0;
}

#endif
