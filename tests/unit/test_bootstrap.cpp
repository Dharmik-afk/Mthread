#include <mtest/macros.hpp>
#include <mthread/macros.hpp>

import std;
import mthread;
import mtest;

SUITE_BEGIN("mthread.bootstrap", "[v0.0.1][modules]")

TEST("library version matches macros and VERSION file") {
    const auto ver = mthread::library_version();
    EXPECT_EQ(ver.major, MTHREAD_VERSION_MAJOR);
    EXPECT_EQ(ver.minor, MTHREAD_VERSION_MINOR);
    EXPECT_EQ(ver.patch, MTHREAD_VERSION_PATCH);
    EXPECT_EQ(ver.string, std::string_view{MTHREAD_VERSION_STRING});

    const int expected_abi =
        (MTHREAD_VERSION_MAJOR * 10000) + (MTHREAD_VERSION_MINOR * 100) + MTHREAD_VERSION_PATCH;
    REQUIRE_EQ(mthread::detail::umbrella_abi_version(), expected_abi);
}

TEST("MTHREAD_ASSERT passes for valid expressions") {
    const int value = 42;
    MTHREAD_ASSERT(value == 42);
    EXPECT_EQ(value, 42);
}

TEST("std module integration works in test TU") {
    std::vector<int> values{1, 2, 3, 4};
    const int sum = std::accumulate(values.begin(), values.end(), 0);
    EXPECT_EQ(sum, 10);
}

SUITE_END()
