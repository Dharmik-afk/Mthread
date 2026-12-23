#include <mthread/macros.hpp>

import std;
import mthread;

static_assert(MTHREAD_NO_EXCEPTIONS == 1);
static_assert(sizeof(mthread::error) == 8);
static_assert(alignof(mthread::error) == 8);
static_assert(std::is_trivially_copyable_v<mthread::error>);
static_assert(std::atomic<mthread::error>::is_always_lock_free);

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) ||                         \
    __has_feature(memory_sanitizer)
#define MTHREAD_PARITY_HAS_SANITIZER 1
#endif
#endif
#if !defined(MTHREAD_PARITY_HAS_SANITIZER) &&                                                      \
    (defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__))
#define MTHREAD_PARITY_HAS_SANITIZER 1
#endif

#if !defined(MTHREAD_PARITY_HAS_SANITIZER)
namespace {

thread_local bool g_track_allocs = false;
thread_local std::size_t g_alloc_count = 0;

void* tracked_malloc(std::size_t size) noexcept {
    if (g_track_allocs) {
        ++g_alloc_count;
    }
    return std::malloc(size == 0 ? 1 : size);
}

} // namespace

void* operator new(std::size_t size) {
    return tracked_malloc(size);
}
void* operator new[](std::size_t size) {
    return tracked_malloc(size);
}
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
    return tracked_malloc(size);
}
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
    return tracked_malloc(size);
}
void operator delete(void* ptr) noexcept {
    std::free(ptr);
}
void operator delete[](void* ptr) noexcept {
    std::free(ptr);
}
void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}
void operator delete[](void* ptr, std::size_t) noexcept {
    std::free(ptr);
}
#endif

using namespace std::chrono_literals;

namespace {

struct parity_coro {
    struct promise_type {
        mthread::result<int> value{mthread::fail(mthread::errc::invalid_state)};
        parity_coro get_return_object() noexcept {
            return {std::coroutine_handle<promise_type>::from_promise(*this)};
        }
        std::suspend_never initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        void return_value(mthread::result<int> res) noexcept { value = res; }
        void unhandled_exception() noexcept { std::abort(); }
    };
    std::coroutine_handle<promise_type> handle;
    ~parity_coro() {
        if (handle) {
            handle.destroy();
        }
    }
};

parity_coro run_co_try(bool should_fail) {
    auto step = [should_fail]() -> mthread::result<int> {
        if (should_fail) {
            return mthread::fail(mthread::errc::cancelled);
        }
        return mthread::ok(21);
    };
    MTHREAD_CO_TRY(v, step());
    co_return mthread::ok(v * 2);
}

struct parity_receiver {
    using receiver_concept = mthread::receiver_t;
    int* out;
    void set_value(int v) noexcept { *out = v; }
    void set_error(mthread::error) noexcept {}
    void set_stopped() noexcept {}
};

struct parity_sender {
    using sender_concept = mthread::sender_t;
    int val;
    struct op_state {
        int val;
        parity_receiver rcvr;
        void start() noexcept { mthread::set_value(rcvr, val); }
    };
    [[nodiscard]] op_state connect(parity_receiver rcvr) const noexcept {
        return {.val = val, .rcvr = rcvr};
    }
};

struct parity_scheduler {
    using scheduler_concept = mthread::scheduler_t;
    [[nodiscard]] parity_sender schedule() const noexcept { return {.val = 7}; }
    friend bool operator==(parity_scheduler, parity_scheduler) noexcept = default;
};

struct dlist_node {
    int id{0};
    mthread::core::detail::intrusive_dlist_hook<dlist_node> hook{};
};

} // namespace

int main() {
    const auto ver = mthread::library_version();
    MTHREAD_ASSERT(ver.major == MTHREAD_VERSION_MAJOR);
    MTHREAD_ASSERT(ver.minor == MTHREAD_VERSION_MINOR);
    MTHREAD_ASSERT(ver.patch == MTHREAD_VERSION_PATCH);
    MTHREAD_ASSERT(ver.string == std::string_view{MTHREAD_VERSION_STRING});

    if (mthread::detail::umbrella_abi_version() <= 0) {
        return 1;
    }

    // Error & result<T> without exceptions
    const auto ok_coro = run_co_try(false);
    MTHREAD_ASSERT(ok_coro.handle.promise().value.has_value());
    MTHREAD_ASSERT(*ok_coro.handle.promise().value == 42);

    const auto fail_coro = run_co_try(true);
    MTHREAD_ASSERT(!fail_coro.handle.promise().value.has_value());
    MTHREAD_ASSERT(fail_coro.handle.promise().value.error() == mthread::errc::cancelled);

    const auto sys_err = mthread::error::from_errno(2);
    MTHREAD_ASSERT(sys_err.is_error());
    MTHREAD_ASSERT(!sys_err.message().empty());

    // Stop token, callbacks, linked stop source, and std_stop_bridge
    mthread::inplace_stop_source root;
    mthread::linked_stop_source child{root.get_token()};
    bool cb_ran = false;
    mthread::inplace_stop_callback cb{child.get_token(), [&cb_ran] { cb_ran = true; }};
    std::stop_source std_src;
    mthread::std_stop_bridge bridge{child.get_token(), std_src};
    root.request_stop();
    MTHREAD_ASSERT(cb_ran);
    MTHREAD_ASSERT(child.stop_requested());
    MTHREAD_ASSERT(std_src.stop_requested());

    // Clock, task_context, and TLS shield
    const auto dl = mthread::steady_clock().deadline_after(50ms);
    const mthread::task_context ctx{{
        .stop_token = child.get_token(),
        .deadline = dl,
        .trace = mthread::trace_id{11},
        .span = mthread::span_id{22},
    }};
    {
        mthread::thread_context_guard guard{ctx};
        MTHREAD_ASSERT(mthread::task_context::current().trace().value == 11);
        {
            mthread::thread_cancellation_shield shield;
            MTHREAD_ASSERT(!mthread::task_context::current().stop_token().stop_requested());
        }
        MTHREAD_ASSERT(mthread::task_context::current().stop_token().stop_requested());
    }

    // Intrusive list, cache alignment, and concepts
    mthread::core::detail::intrusive_dlist<dlist_node, &dlist_node::hook> dl_list;
    dlist_node n1{.id = 1};
    dl_list.push_back(n1);
    MTHREAD_ASSERT(n1.hook.is_linked());
    dl_list.erase(n1);
    MTHREAD_ASSERT(dl_list.is_empty());

    mthread::cache_aligned<std::atomic<int>> counter{0};
    counter.value.fetch_add(1, std::memory_order_relaxed);
    mthread::cpu_pause();
    mthread::cpu_yield();

    parity_scheduler sched;
    MTHREAD_ASSERT(sched == parity_scheduler{});
    int out = 0;
    auto op = mthread::connect(mthread::schedule(sched), parity_receiver{&out});
    mthread::start(op);
    MTHREAD_ASSERT(out == 7);

#if MTHREAD_ENABLE_DIAG
    const auto formatted = std::format("{}", mthread::error{mthread::errc::timed_out});
    MTHREAD_ASSERT(formatted == "generic:2 (operation timed out)");
#endif

#if !defined(MTHREAD_PARITY_HAS_SANITIZER)
    {
        // Warm up steady_clock() singleton outside zero-alloc window
        (void)mthread::steady_clock().now();
        g_alloc_count = 0;
        g_track_allocs = true;

        mthread::inplace_stop_source z_root;
        mthread::linked_stop_source z_child{z_root.get_token()};
        bool z_ran = false;
        mthread::inplace_stop_callback z_cb{z_child.get_token(), [&z_ran] { z_ran = true; }};
        const mthread::task_context z_ctx{{
            .stop_token = z_child.get_token(),
            .deadline = mthread::steady_clock().deadline_after(10ms),
            .trace = mthread::trace_id{1},
            .span = mthread::span_id{2},
        }};
        {
            mthread::thread_context_guard z_guard{z_ctx};
            mthread::thread_cancellation_shield z_shield;
            z_root.request_stop();
        }
        char err_buf[256]{};
        const auto sys_msg = mthread::error::from_errno(2).format_message(err_buf, sizeof(err_buf));
        MTHREAD_ASSERT(!sys_msg.empty());
        MTHREAD_ASSERT(z_ran);

        g_track_allocs = false;
        MTHREAD_ASSERT(g_alloc_count == 0);
    }
#endif

    return 0;
}
