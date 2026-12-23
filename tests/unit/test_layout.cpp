#include <cstddef>
#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mtest;

namespace {

struct padded_counters {
    std::uint8_t leading{0};
    mthread::cache_aligned<std::atomic<std::uint64_t>> first{0};
    mthread::cache_aligned<std::atomic<std::uint64_t>> second{0};
};

static_assert(sizeof(mthread::error) == 8);
static_assert(alignof(mthread::error) == 8);
static_assert(std::is_trivially_copyable_v<mthread::error>);
static_assert(std::is_standard_layout_v<mthread::error>);
static_assert(std::atomic<mthread::error>::is_always_lock_free);

static_assert(sizeof(mthread::cache_aligned<std::atomic<std::uint64_t>>) ==
              mthread::cache_line_size);
static_assert(alignof(mthread::cache_aligned<std::atomic<std::uint64_t>>) ==
              mthread::cache_line_size);
static_assert(std::is_standard_layout_v<mthread::cache_aligned<std::atomic<std::uint64_t>>>);
static_assert(offsetof(padded_counters, first) >= mthread::cache_line_size);
static_assert((offsetof(padded_counters, first) % mthread::cache_line_size) == 0);
static_assert((offsetof(padded_counters, second) - offsetof(padded_counters, first)) >=
              mthread::cache_line_size);
static_assert((offsetof(padded_counters, second) % mthread::cache_line_size) == 0);

static_assert(sizeof(mthread::inplace_stop_token) == sizeof(void*));
static_assert(std::is_trivially_copyable_v<mthread::inplace_stop_token>);
static_assert(std::is_trivially_copyable_v<mthread::never_stop_token>);

static_assert(std::is_trivially_copyable_v<mthread::trace_id>);
static_assert(std::is_trivially_copyable_v<mthread::span_id>);
static_assert(std::is_trivially_copyable_v<mthread::task_context>);
static_assert(std::is_trivially_copyable_v<mthread::clock_source::time_point>);

} // namespace

SUITE_BEGIN("mthread.layout", "[v0.0.2][layout]")

TEST("error and cache_aligned hardware layout contracts hold") {
    EXPECT_EQ(sizeof(mthread::error), std::size_t{8});
    EXPECT_EQ(alignof(mthread::error), std::size_t{8});
    EXPECT(std::atomic<mthread::error>::is_always_lock_free);
    EXPECT_EQ(sizeof(mthread::cache_aligned<std::atomic<std::uint64_t>>), mthread::cache_line_size);

    padded_counters counters;
    const auto first_addr = reinterpret_cast<std::uintptr_t>(&counters.first);
    const auto second_addr = reinterpret_cast<std::uintptr_t>(&counters.second);
    EXPECT_EQ(first_addr % mthread::cache_line_size, std::uintptr_t{0});
    EXPECT_EQ(second_addr % mthread::cache_line_size, std::uintptr_t{0});
    EXPECT_GE(second_addr - first_addr, mthread::cache_line_size);
}

SUITE_END()
