#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mtest;

using namespace std::chrono_literals;

namespace {

struct virtual_test_clock final : public mthread::clock_source_base<virtual_test_clock, true> {
    duration offset{0};

    [[nodiscard]] time_point now() const noexcept { return time_point{offset}; }

    template <typename Rep, typename Period>
    void advance(std::chrono::duration<Rep, Period> delta) noexcept {
        offset += std::chrono::duration_cast<duration>(delta);
    }
};

struct slist_item {
    int id{0};
    mthread::core::detail::intrusive_slist_hook<slist_item> hook{};
};

struct dlist_item {
    int id{0};
    mthread::core::detail::intrusive_dlist_hook<dlist_item> hook{};
};

struct test_receiver {
    using receiver_concept = mthread::receiver_t;
    int* value_out{nullptr};
    mthread::error* err_out{nullptr};
    bool* stopped_out{nullptr};

    void set_value(int v) noexcept {
        if (value_out != nullptr) {
            *value_out = v;
        }
    }
    void set_error(mthread::error e) noexcept {
        if (err_out != nullptr) {
            *err_out = e;
        }
    }
    void set_stopped() noexcept {
        if (stopped_out != nullptr) {
            *stopped_out = true;
        }
    }
};

struct test_sender {
    using sender_concept = mthread::sender_t;
    int payload{0};

    struct op_state {
        int payload;
        test_receiver rcvr;
        void start() noexcept { mthread::set_value(rcvr, payload); }
    };

    [[nodiscard]] op_state connect(test_receiver rcvr) const noexcept {
        return {.payload = payload, .rcvr = rcvr};
    }
};

struct test_scheduler {
    using scheduler_concept = mthread::scheduler_t;
    int id{1};

    [[nodiscard]] test_sender schedule() const noexcept { return {.payload = id}; }
    friend bool operator==(test_scheduler, test_scheduler) noexcept = default;
};

struct test_stream {
    using value_type = int;
    struct awaiter {
        [[nodiscard]] bool await_ready() const noexcept { return true; }
        void await_suspend(std::coroutine_handle<>) const noexcept {}
        [[nodiscard]] std::optional<int> await_resume() const noexcept { return std::nullopt; }
    };
    [[nodiscard]] awaiter next() noexcept { return {}; }
};

static_assert(mthread::stop_token_like<mthread::inplace_stop_token>);
static_assert(mthread::stop_token_like<mthread::never_stop_token>);
static_assert(mthread::stop_token_like<std::stop_token>);
static_assert(mthread::operation_state<test_sender::op_state>);
static_assert(mthread::receiver_of<test_receiver, int>);
static_assert(mthread::sender_to<test_sender, test_receiver>);
static_assert(mthread::scheduler<test_scheduler>);
static_assert(mthread::awaitable<test_stream::awaiter>);
static_assert(mthread::async_stream<test_stream>);

struct mini_coro_result {
    struct promise_type {
        mthread::result<int> value{mthread::fail(mthread::errc::invalid_state)};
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

struct self_removing_callback {
    std::optional<mthread::inplace_stop_callback<self_removing_callback>>* holder{nullptr};
    bool* ran{nullptr};

    void operator()() const noexcept {
        *ran = true;
        holder->reset();
    }
};

} // namespace

SUITE_BEGIN("mthread.core", "[v0.0.2][core]")

TEST("error domain, errno, and non-aliasing messages") {
    constexpr mthread::error ok_err;
    EXPECT(ok_err.is_ok());
    EXPECT_FALSE(ok_err.is_error());
    EXPECT((ok_err.to_errc() == mthread::errc::ok));

    constexpr mthread::error zero_custom{mthread::error_domain::io, 0};
    EXPECT(zero_custom.is_ok());
    EXPECT((zero_custom.domain() == mthread::error_domain::none));

    constexpr mthread::error timeout_err{mthread::errc::timed_out};
    EXPECT(timeout_err.is_error());
    EXPECT((timeout_err.domain() == mthread::error_domain::generic));
    EXPECT_EQ(timeout_err.domain_name(), std::string_view{"generic"});
    EXPECT_EQ(timeout_err.static_message(), std::string_view{"operation timed out"});
    EXPECT((timeout_err.to_errc() == mthread::errc::timed_out));

    constexpr mthread::error user_err{static_cast<mthread::error_domain>(1042), 7};
    EXPECT_EQ(user_err.domain_name(), std::string_view{"user"});

    const auto err_noent = mthread::error::from_errno(2);
    const auto err_perm = mthread::error::from_errno(13);
    const std::string msg1 = err_noent.message();
    const std::string msg2 = err_perm.message();
    EXPECT_NE(msg1, msg2);

    const auto r_ok = mthread::ok(42);
    EXPECT(r_ok.has_value());
    EXPECT_EQ(*r_ok, 42);

    const mthread::result<int> r_fail = mthread::fail(mthread::errc::invalid_argument);
    EXPECT_FALSE(r_fail.has_value());
    EXPECT((r_fail.error() == mthread::errc::invalid_argument));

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
        EXPECT((mthread::error_from_current_exception() == mthread::errc::out_of_memory));
    }
#endif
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

TEST("inplace_stop_source, callbacks, self-removal, and bridges") {
    mthread::inplace_stop_source root;
    const auto token = root.get_token();
    EXPECT(token.stop_possible());
    EXPECT_FALSE(token.stop_requested());

    bool lambda_fired = false;
    {
        mthread::inplace_stop_callback cb{token, [&lambda_fired] { lambda_fired = true; }};
        EXPECT_FALSE(lambda_fired);
    }
    EXPECT_FALSE(lambda_fired);

    // Self-destructing callback inside request_stop()
    std::optional<mthread::inplace_stop_callback<self_removing_callback>> self_cb;
    bool self_ran = false;
    self_cb.emplace(token, self_removing_callback{.holder = &self_cb, .ran = &self_ran});

    mthread::linked_stop_source child{token};
    std::stop_source std_src;
    mthread::std_stop_bridge bridge{child.get_token(), std_src};

    EXPECT(root.request_stop());
    EXPECT_FALSE(root.request_stop());
    EXPECT(token.stop_requested());
    EXPECT(self_ran);
    EXPECT_FALSE(self_cb.has_value());
    EXPECT(child.stop_requested());
    EXPECT(std_src.stop_requested());

    // Registering after stop executes immediately inline
    bool late_ran = false;
    mthread::inplace_stop_callback late_cb{token, [&late_ran] { late_ran = true; }};
    EXPECT(late_ran);

    // Reverse bridge: std::stop_token -> linked_stop_source
    std::stop_source ext_std;
    mthread::linked_stop_source from_std{ext_std.get_token()};
    EXPECT_FALSE(from_std.stop_requested());
    ext_std.request_stop();
    EXPECT(from_std.stop_requested());

    // Never stop token
    mthread::never_stop_token never;
    EXPECT_FALSE(never.stop_possible());
    EXPECT_FALSE(never.stop_requested());
}

TEST("concurrent inplace_stop_source callback deregistration is race-free") {
    for (int iter = 0; iter < 50; ++iter) {
        mthread::inplace_stop_source src;
        std::atomic<bool> started{false};
        std::atomic<int> count{0};

        std::thread stopper([&] {
            while (!started.load(std::memory_order_acquire)) {
                mthread::cpu_pause();
            }
            src.request_stop();
        });

        {
            mthread::inplace_stop_callback cb{
                src.get_token(), [&count] { count.fetch_add(1, std::memory_order_relaxed); }};
            started.store(true, std::memory_order_release);
        }
        stopper.join();
        EXPECT_LE(count.load(), 1);
    }
}

TEST("intrusive_slist and intrusive_dlist handle singletons and splices") {
    mthread::core::detail::intrusive_slist<slist_item, &slist_item::hook> sl;
    slist_item s1{.id = 1};
    slist_item s2{.id = 2};
    slist_item s3{.id = 3};

    EXPECT(sl.is_empty());
    sl.push_back(s1);
    EXPECT(s1.hook.is_linked());
    EXPECT_EQ(sl.front(), &s1);
    EXPECT_EQ(sl.back(), &s1);
    EXPECT_EQ(sl.pop_front(), &s1);
    EXPECT_FALSE(s1.hook.is_linked());
    EXPECT(sl.is_empty());

    sl.push_back(s2);
    sl.push_front(s1);
    sl.push_back(s3);
    auto moved = sl.take_all();
    EXPECT(sl.is_empty());
    EXPECT_EQ(moved.pop_front(), &s1);
    EXPECT_EQ(moved.pop_front(), &s2);
    EXPECT_EQ(moved.pop_front(), &s3);
    EXPECT(moved.is_empty());

    mthread::core::detail::intrusive_dlist<dlist_item, &dlist_item::hook> dl;
    dlist_item d1{.id = 10};
    dlist_item d2{.id = 20};
    dlist_item d3{.id = 30};

    dl.push_back(d1);
    EXPECT(d1.hook.is_linked());
    dl.erase(d1);
    EXPECT_FALSE(d1.hook.is_linked());
    EXPECT(dl.is_empty());

    dl.push_back(d1);
    dl.push_back(d2);
    dl.push_back(d3);
    dl.erase(d2);
    EXPECT_FALSE(d2.hook.is_linked());
    EXPECT_EQ(dl.pop_front(), &d1);
    EXPECT_EQ(dl.pop_back(), &d3);
    EXPECT(dl.is_empty());
}

TEST("clock_source and task_context propagate deadlines, traces, and shields") {
    auto& sys_clk = mthread::steady_clock();
    EXPECT_FALSE(sys_clk.is_virtual());
    const auto t0 = sys_clk.now();
    const auto dl = sys_clk.deadline_after(10ms);
    EXPECT((dl >= t0));

    virtual_test_clock vclk;
    EXPECT(vclk.is_virtual());
    vclk.advance(100ms);
    EXPECT((vclk.now() == mthread::clock_source::time_point{100ms}));

    mthread::inplace_stop_source stop_src;
    const mthread::task_context base{{
        .stop_token = stop_src.get_token(),
        .clock = &vclk,
        .deadline = vclk.deadline_after(50ms), // 150ms
        .trace = mthread::trace_id{99},
        .span = mthread::span_id{1},
    }};

    // Clamps to earlier deadline (never widens beyond 150ms)
    const auto widened = base.with_timeout(500ms);
    EXPECT((widened.deadline() == mthread::clock_source::time_point{150ms}));
    const auto tightened = base.with_timeout(10ms);
    EXPECT((tightened.deadline() == mthread::clock_source::time_point{110ms}));

    // Switching clock clears inherited deadline unless explicitly overridden
    const auto switched = base.with_clock(sys_clk);
    EXPECT_FALSE(switched.deadline().has_value());

    {
        mthread::thread_context_guard guard{base};
        EXPECT((mthread::task_context::current().trace() == mthread::trace_id{99}));
        stop_src.request_stop();
        EXPECT(mthread::task_context::current().stop_token().stop_requested());

        {
            mthread::thread_cancellation_shield shield;
            EXPECT(mthread::task_context::current().is_shielded());
            EXPECT_FALSE(mthread::task_context::current().stop_token().stop_requested());
        }
        EXPECT(mthread::task_context::current().stop_token().stop_requested());
    }
    EXPECT((mthread::task_context::current().trace() == mthread::trace_id{0}));
}

TEST("concepts and CPOs dispatch cleanly") {
    test_scheduler sched;
    EXPECT((sched == test_scheduler{1}));
    int out = 0;
    auto op = mthread::connect(mthread::schedule(sched), test_receiver{.value_out = &out});
    mthread::start(op);
    EXPECT_EQ(out, 1);

    mthread::cpu_pause();
    mthread::cpu_yield();
    mthread::cache_aligned<int> aligned_val{7};
    EXPECT_EQ(aligned_val.value, 7);
}

#if MTHREAD_ENABLE_DIAG
TEST("mthread.diag formatters produce expected representations") {
    const auto ver_str = std::format("{}", mthread::library_version());
    EXPECT_EQ(ver_str, std::string{MTHREAD_VERSION_STRING});

    const mthread::error ok_err;
    EXPECT_EQ(std::format("{}", ok_err), std::string{"ok"});

    const mthread::error timeout_err{mthread::errc::timed_out};
    EXPECT_EQ(std::format("{}", timeout_err), std::string{"generic:2 (operation timed out)"});
    EXPECT_EQ(std::format("{}", mthread::error_domain::io), std::string{"io"});
    EXPECT_EQ(std::format("{}", mthread::errc::cancelled), std::string{"operation cancelled"});

    const mthread::clock_source::time_point tp{42ns};
    EXPECT_EQ(std::format("{}", tp), std::string{"42ns"});

    mthread::inplace_stop_source src;
    EXPECT_EQ(std::format("{}", src.get_token()),
              std::string{"stop_token(possible=true, requested=false)"});

    const mthread::task_context ctx{{.trace = mthread::trace_id{7}, .span = mthread::span_id{3}}};
    EXPECT_EQ(std::format("{}", ctx),
              std::string{"task_context(trace=7, span=3, deadline=none, shielded=false)"});
}
#endif

SUITE_END()
