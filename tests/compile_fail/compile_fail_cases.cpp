#include <mthread/macros.hpp>

import std;
import mthread;

using namespace std::chrono_literals;

#if defined(MTHREAD_CF_IGNORED_RESULT)
[[nodiscard]] mthread::result<int> cf_compute() {
    return 1;
}
void cf_run() {
    cf_compute();
}

#elif defined(MTHREAD_CF_IGNORED_ERROR)
mthread::error cf_check() {
    return mthread::errc::invalid_state;
}
void cf_run() {
    cf_check();
}

#elif defined(MTHREAD_CF_BARE_INT_ERROR)
void cf_run() {
    [[maybe_unused]] mthread::error err{42};
}

#elif defined(MTHREAD_CF_SWAPPED_TRACE_SPAN)
void cf_run() {
    [[maybe_unused]] const mthread::task_context ctx{{
        .trace = mthread::span_id{10},
        .span = mthread::trace_id{20},
    }};
}

#elif defined(MTHREAD_CF_UNITLESS_TIMEOUT)
void cf_run() {
    [[maybe_unused]] auto dl = mthread::steady_clock().deadline_after(250);
}

#elif defined(MTHREAD_CF_SWAPPED_TIMEOUT_DEADLINE)
void cf_run() {
    [[maybe_unused]] const mthread::task_context ctx{{
        .deadline = 250ms,
    }};
}

#elif defined(MTHREAD_CF_MIXED_CLOCK_DOMAIN)
void cf_run() {
    [[maybe_unused]] const mthread::task_context ctx{{
        .deadline = std::chrono::system_clock::now(),
    }};
}

#elif defined(MTHREAD_CF_COPY_STOP_SOURCE)
void cf_run() {
    mthread::inplace_stop_source s1;
    [[maybe_unused]] auto s2 = s1;
}

#elif defined(MTHREAD_CF_IGNORED_CONTEXT)
void cf_run() {
    auto ctx = mthread::task_context::background();
    ctx.with_timeout(250ms);
}

#elif defined(MTHREAD_CF_UNNAMED_SHIELD)
void cf_run() {
    mthread::thread_cancellation_shield{};
}

#elif defined(MTHREAD_CF_CONCEPT_OP_STATE)
struct bad_op {
    void start() {} // missing noexcept
};
static_assert(mthread::operation_state<bad_op>);

#elif defined(MTHREAD_CF_CONCEPT_RECEIVER)
struct bad_receiver {
    using receiver_concept = mthread::receiver_t;
    void set_error(mthread::error) {} // missing noexcept
    void set_stopped() noexcept {}
};
static_assert(mthread::receiver<bad_receiver>);

#elif defined(MTHREAD_CF_CONCEPT_SENDER)
struct bad_sender {
    using sender_concept = mthread::sender_t;
    bad_sender(bad_sender&&) = delete;
};
static_assert(mthread::sender<bad_sender>);

#elif defined(MTHREAD_CF_CONCEPT_SCHEDULER)
struct not_a_sender {};
struct bad_scheduler {
    using scheduler_concept = mthread::scheduler_t;
    not_a_sender schedule() const noexcept { return {}; }
    friend bool operator==(bad_scheduler, bad_scheduler) noexcept = default;
};
static_assert(mthread::scheduler<bad_scheduler>);

#elif defined(MTHREAD_CF_CONCEPT_STOP_TOKEN)
struct bad_token {
    int stop_requested() const noexcept { return 0; }
    bool stop_possible() const noexcept { return false; }
};
static_assert(mthread::stop_token_like<bad_token>);

#elif defined(MTHREAD_CF_CONCEPT_AWAITABLE)
struct bad_awaitable {
    bool await_ready() const noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) const noexcept {}
};
static_assert(mthread::awaitable<bad_awaitable>);

#elif defined(MTHREAD_CF_CONCEPT_ASYNC_STREAM)
struct bad_stream {
    int next() noexcept { return 0; }
};
static_assert(mthread::async_stream<bad_stream>);

#elif defined(MTHREAD_CF_BAD_FORMAT)
void cf_run() {
    mthread::error err{mthread::errc::timed_out};
    [[maybe_unused]] auto s = std::format("{:invalid}", err);
}

#elif defined(MTHREAD_CF_THROW_IN_NOEXCEPT)
void cf_run() {
    [[maybe_unused]] int x = mthread::value_or_throw(mthread::ok(1));
}
#endif

int main() {
    return 0;
}
