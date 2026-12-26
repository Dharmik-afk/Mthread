#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mtest;

using namespace std::chrono_literals;

namespace {

struct mini_coro_result {
    struct promise_type {
        mthread::result<int> value{mthread::fail(mthread::errc::misuse)};
        mini_coro_result get_return_object() noexcept {
            return {std::coroutine_handle<promise_type>::from_promise(*this)};
        }
        std::suspend_never initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        void return_value(mthread::result<int> res) noexcept { value = res; }
        void unhandled_exception() noexcept { std::abort(); }
    };
    std::coroutine_handle<promise_type> handle;
    ~mini_coro_result() {
        if (handle) {
            handle.destroy();
        }
    }
    [[nodiscard]] mthread::result<int> get() const noexcept { return handle.promise().value; }
};

struct mini_coro_void {
    struct promise_type {
        mthread::result<void> value{mthread::ok()};
        mini_coro_void get_return_object() noexcept {
            return {std::coroutine_handle<promise_type>::from_promise(*this)};
        }
        std::suspend_never initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        void return_value(mthread::result<void> res) noexcept { value = res; }
        void unhandled_exception() noexcept { std::abort(); }
    };
    std::coroutine_handle<promise_type> handle;
    ~mini_coro_void() {
        if (handle) {
            handle.destroy();
        }
    }
    [[nodiscard]] mthread::result<void> get() const noexcept { return handle.promise().value; }
};

mini_coro_result coro_try_value(bool should_fail) {
    auto step = [should_fail]() -> mthread::result<int> {
        if (should_fail) {
            return mthread::fail(mthread::errc::timed_out);
        }
        return 21;
    };
    MTHREAD_CO_TRY(v, step());
    co_return mthread::ok(v * 2);
}

mini_coro_void coro_try_void(bool should_fail) {
    auto step = [should_fail]() -> mthread::result<void> {
        if (should_fail) {
            return mthread::fail(mthread::errc::cancelled);
        }
        return mthread::ok();
    };
    MTHREAD_CO_TRY_VOID(step());
    co_return mthread::ok();
}

} // namespace

SUITE_BEGIN("mthread.core", "[core]")

TEST("error, errc messages, and result helpers work as expected") {
    constexpr mthread::error ok_err;
    EXPECT(ok_err.is_ok());
    EXPECT_FALSE(ok_err.is_error());
    EXPECT_EQ(ok_err.message(), std::string_view{"ok"});

    constexpr mthread::error timed{mthread::errc::timed_out};
    EXPECT(timed.is_error());
    EXPECT_EQ(timed.message(), std::string_view{"timed out"});
    EXPECT_EQ(mthread::error{mthread::errc::cancelled}.message(), std::string_view{"cancelled"});
    EXPECT_EQ(mthread::error{mthread::errc::closed}.message(), std::string_view{"closed"});
    EXPECT_EQ(mthread::error{mthread::errc::invalid_argument}.message(),
              std::string_view{"invalid argument"});
    EXPECT_EQ(mthread::error{mthread::errc::misuse}.message(), std::string_view{"misuse"});
    EXPECT_EQ(mthread::error{mthread::errc::resource_exhausted}.message(),
              std::string_view{"resource exhausted"});
    EXPECT((mthread::error{mthread::errc::closed} == mthread::errc::closed));
    EXPECT((mthread::errc::closed == mthread::error{mthread::errc::closed}));
    EXPECT_EQ(std::format("{}", mthread::error{mthread::errc::timed_out}),
              std::string{"timed out"});
    EXPECT_EQ(std::format("{}", mthread::errc::resource_exhausted),
              std::string{"resource exhausted"});

    const auto r_ok = mthread::ok(42);
    EXPECT(r_ok.has_value());
    EXPECT_EQ(*r_ok, 42);

    const mthread::result<int> r_fail = mthread::fail(mthread::errc::invalid_argument);
    EXPECT_FALSE(r_fail.has_value());
    EXPECT((r_fail.error() == mthread::errc::invalid_argument));

    const auto move_only = mthread::ok(std::make_unique<int>(99));
    EXPECT(move_only.has_value());
    EXPECT_EQ(**move_only, 99);

#if !MTHREAD_NO_EXCEPTIONS
    bool caught = false;
    try {
        [[maybe_unused]] const int v = mthread::value_or_throw(r_fail);
    } catch (const mthread::error_exception& ex) {
        caught = ex.value() == mthread::errc::invalid_argument;
    }
    EXPECT(caught);

    try {
        throw std::bad_alloc{};
    } catch (...) {
        EXPECT((mthread::error_from_current_exception() == mthread::errc::resource_exhausted));
    }
#endif
}

TEST("stopwatch and deadline measure, expire, and saturate cleanly") {
    mthread::stopwatch sw;
    std::this_thread::sleep_for(5ms);
    EXPECT_GE(sw.elapsed<std::chrono::milliseconds>(), 1ms);
    sw.reset();
    EXPECT_LT(sw.elapsed<std::chrono::milliseconds>(), 50ms);

    constexpr mthread::deadline def_dl;
    constexpr mthread::deadline never_dl = mthread::deadline::never();
    EXPECT((def_dl == never_dl));
    EXPECT_FALSE(never_dl.expired());
    EXPECT_EQ(never_dl.remaining(), mthread::duration::max());
    EXPECT_EQ(never_dl.when(), mthread::time_point::max());

    mthread::deadline expired_zero{0ms};
    EXPECT(expired_zero.expired());
    EXPECT_EQ(expired_zero.remaining(), mthread::duration::zero());

    mthread::deadline expired_neg{-10ms};
    EXPECT(expired_neg.expired());
    EXPECT_EQ(expired_neg.remaining(), mthread::duration::zero());

    mthread::deadline huge_dl{std::chrono::hours{3000000}};
    EXPECT((huge_dl == mthread::deadline::never()));

    mthread::deadline huge_fp{std::chrono::duration<double>{1e20}};
    EXPECT((huge_fp == mthread::deadline::never()));

    mthread::deadline short_dl{15ms};
    EXPECT_FALSE(short_dl.expired());
    std::this_thread::sleep_for(25ms);
    EXPECT(short_dl.expired());
    EXPECT_EQ(short_dl.remaining(), mthread::duration::zero());

    const auto at_tp = mthread::clock::now() + 20ms;
    const auto at_dl = mthread::deadline::at(at_tp);
    EXPECT_EQ(at_dl.when(), at_tp);
}

TEST("MTHREAD_CO_TRY and MTHREAD_CO_TRY_VOID propagate failures") {
    const auto ok_val = coro_try_value(false).get();
    EXPECT(ok_val.has_value());
    EXPECT_EQ(*ok_val, 42);

    const auto fail_val = coro_try_value(true).get();
    EXPECT_FALSE(fail_val.has_value());
    EXPECT((fail_val.error() == mthread::errc::timed_out));

    EXPECT(coro_try_void(false).get().has_value());
    const auto fail_void = coro_try_void(true).get();
    EXPECT_FALSE(fail_void.has_value());
    EXPECT((fail_void.error() == mthread::errc::cancelled));
}

TEST("unique_fn supports inline, heap-fallback, and move-only callables") {
    int sum = 0;
    mthread::core::detail::unique_fn<void() noexcept> inline_fn{
        [p = std::make_unique<int>(15), &sum]() noexcept { sum += *p; }};
    auto moved_inline = std::move(inline_fn);
    EXPECT(static_cast<bool>(moved_inline));
    moved_inline();
    EXPECT_EQ(sum, 15);

    std::array<std::uint64_t, 16> big_payload{};
    big_payload[0] = 7;
    big_payload[15] = 20;
    mthread::core::detail::unique_fn<void() noexcept> heap_fn{
        [big_payload, p = std::make_unique<int>(3), &sum]() noexcept {
            sum += static_cast<int>(big_payload[0] + big_payload[15]) + *p;
        }};
    auto moved_heap = std::move(heap_fn);
    moved_heap();
    EXPECT_EQ(sum, 45);
}

TEST("stop_source, stop_token, and stop_hook handle cancellation and lifetime safely") {
    mthread::stop_token empty_tok;
    EXPECT_FALSE(empty_tok.valid());
    EXPECT_FALSE(empty_tok.requested());
    EXPECT(empty_tok.check().has_value());
    EXPECT(empty_tok.sleep(1ms));
    EXPECT(empty_tok.sleep(0ms));
    auto empty_hook = empty_tok.on_request([]() noexcept {});
    EXPECT_FALSE(empty_hook.valid());

    mthread::stop_source src;
    auto tok = src.token();
    EXPECT(tok.valid());
    EXPECT_FALSE(tok.requested());
    EXPECT(tok.check().has_value());

    bool removed_before_stop = false;
    {
        auto h = tok.on_request([&removed_before_stop]() noexcept { removed_before_stop = true; });
        EXPECT(h.valid());
        h.remove();
        EXPECT_FALSE(h.valid());
    }

    // Cross-callback removal during request_stop must prevent the second callback from running.
    mthread::stop_hook second_hook;
    bool second_ran = false;
    bool first_ran = false;
    auto first_hook = tok.on_request([&]() noexcept {
        first_ran = true;
        second_hook.remove();
    });
    second_hook = tok.on_request([&second_ran, ptr = std::make_unique<int>(1)]() noexcept {
        if (*ptr == 1) {
            second_ran = true;
        }
    });

    EXPECT(src.request_stop());
    EXPECT_FALSE(src.request_stop());
    EXPECT(src.stop_requested());
    EXPECT(tok.requested());
    EXPECT(!tok.check() && tok.check().error() == mthread::errc::cancelled);
    EXPECT_FALSE(removed_before_stop);
    EXPECT(first_ran);
    EXPECT_FALSE(second_ran);
    EXPECT_FALSE(tok.sleep(10ms));
    EXPECT_FALSE(tok.sleep(0ms));
    EXPECT_FALSE(tok.sleep(mthread::deadline{10ms}));
    EXPECT_FALSE(tok.sleep(mthread::deadline::never()));

    // Late registration runs immediately inline.
    bool late_ran = false;
    auto late_hook = tok.on_request([&late_ran]() noexcept { late_ran = true; });
    EXPECT(late_ran);
    EXPECT_FALSE(late_hook.valid());
}

TEST("stop_token::sleep wakes early and stop_hook::remove synchronizes with running callback") {
    mthread::stop_source src;
    auto tok = src.token();

    std::atomic<bool> sleeping{false};
    std::atomic<bool> sleep_result{true};
    std::thread sleeper([&] {
        sleeping.store(true, std::memory_order_release);
        sleep_result.store(tok.sleep(5s), std::memory_order_release);
    });
    while (!sleeping.load(std::memory_order_acquire)) {
        mthread::cpu_pause();
    }
    std::this_thread::sleep_for(5ms);
    src.request_stop();
    sleeper.join();
    EXPECT_FALSE(sleep_result.load(std::memory_order_acquire));

    // Concurrent stop_hook::remove() waits until an active callback finishes.
    mthread::stop_source sync_src;
    std::atomic<bool> entered{false};
    std::atomic<bool> finished{false};
    auto hook = sync_src.token().on_request([&]() noexcept {
        entered.store(true, std::memory_order_release);
        std::this_thread::sleep_for(15ms);
        finished.store(true, std::memory_order_release);
    });

    std::thread stopper([&] { sync_src.request_stop(); });
    while (!entered.load(std::memory_order_acquire)) {
        mthread::cpu_pause();
    }
    hook.remove();
    EXPECT(finished.load(std::memory_order_acquire));
    stopper.join();
}

TEST("concurrent stop_hook destruction and request_stop are race-free") {
    for (int iter = 0; iter < 50; ++iter) {
        mthread::stop_source src;
        std::atomic<bool> started{false};
        std::atomic<int> count{0};

        std::thread stopper([&] {
            while (!started.load(std::memory_order_acquire)) {
                mthread::cpu_pause();
            }
            src.request_stop();
        });

        {
            auto hook = src.token().on_request(
                [&count]() noexcept { count.fetch_add(1, std::memory_order_relaxed); });
            started.store(true, std::memory_order_release);
        }
        stopper.join();
        EXPECT_LE(count.load(), 1);
    }

    mthread::cpu_pause();
    mthread::cpu_yield();
    mthread::cache_aligned<int> aligned_val{7};
    EXPECT_EQ(aligned_val.value, 7);
}

TEST("concurrent stop request versus blocking wait stress never misses wakeup") {
    for (int iter = 0; iter < 600; ++iter) {
        mthread::stop_source src;
        auto tok = src.token();
        mthread::event ev;
        mthread::queue<int> q{1};
        std::atomic<bool> ready{false};

        std::thread waiter([&] {
            ready.store(true, std::memory_order_release);
            if ((iter % 3) == 0) {
                auto r = ev.await_in(5s, tok);
                EXPECT(!r && r.error() == mthread::errc::cancelled);
            } else if ((iter % 3) == 1) {
                auto r = q.get_in(5s, tok);
                EXPECT(!r && r.error() == mthread::errc::cancelled);
            } else {
                EXPECT_FALSE(tok.sleep(5s));
            }
        });

        while (!ready.load(std::memory_order_acquire)) {
            mthread::cpu_pause();
        }
        if ((iter & 1) == 0) {
            std::this_thread::yield();
        }
        (void)src.request_stop();
        waiter.join();
    }
}

#if MTHREAD_ENABLE_DIAG
TEST("mthread.diag formatters format reworked public types") {
    EXPECT_EQ(std::format("{}", mthread::library_version()), std::string{MTHREAD_VERSION_STRING});
    EXPECT_EQ(std::format("{}", mthread::error{}), std::string{"ok"});
    EXPECT_EQ(std::format("{}", mthread::error{mthread::errc::timed_out}),
              std::string{"timed out"});
    EXPECT_EQ(std::format("{}", mthread::errc::misuse), std::string{"misuse"});

    const mthread::time_point tp{42ns};
    EXPECT_EQ(std::format("{}", tp), std::string{"42ns"});

    mthread::stop_source src;
    EXPECT_EQ(std::format("{}", src.token()),
              std::string{"stop_token(valid=true, requested=false)"});
    src.request_stop();
    EXPECT_EQ(std::format("{}", src.token()),
              std::string{"stop_token(valid=true, requested=true)"});

    EXPECT_EQ(std::format("{}", mthread::task_state::running), std::string{"running"});
    EXPECT_EQ(std::format("{}", mthread::pool_state::closing), std::string{"closing"});
    EXPECT_EQ(std::format("{}", mthread::priority::high), std::string{"high"});

    const auto empty_trace = mthread::stacktrace::capture(0, 0);
    EXPECT(empty_trace.empty());

    std::array<std::uintptr_t, 8> raw_pcs{};
    const std::size_t raw_count = mthread::stacktrace::capture_addresses(raw_pcs);
    const auto trace = mthread::stacktrace::capture(0, 16);
    if (mthread::stacktrace::is_supported()) {
        EXPECT_GT(raw_count, std::size_t{0});
        EXPECT_FALSE(trace.empty());
        const auto text = std::format("{}", trace);
        EXPECT_FALSE(text.empty());
        EXPECT_FALSE(text.ends_with('\n'));
    } else {
        EXPECT_EQ(raw_count, std::size_t{0});
        EXPECT(trace.empty());
    }
}
#endif

SUITE_END()
