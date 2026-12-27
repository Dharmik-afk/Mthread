#include <mthread/macros.hpp>

import std;
import mthread;

int main() {
    const auto ver = mthread::library_version();
    // Exercises the exported extern "C" mthread_on_assert_fail symbol across DLL boundaries.
    MTHREAD_REQUIRE(ver.major >= 0 && ver.minor >= 0 && ver.patch >= 0);

    auto q_res = mthread::queue<int>::create(4);
    MTHREAD_REQUIRE(q_res.has_value());
    auto q = std::move(*q_res);
    MTHREAD_REQUIRE(q.put(42).has_value());
    const auto val = q.get();
    MTHREAD_REQUIRE(val.has_value() && *val == 42);

    mthread::lock mtx;
    {
        auto guard = mtx.try_hold();
        MTHREAD_REQUIRE(guard.has_value());
    }

    auto pool_res = mthread::worker_pool::create(1);
    MTHREAD_REQUIRE(pool_res.has_value());
    auto pool = std::move(*pool_res);
    auto task = pool.run([] { return 7; });
    const auto out = task.get();
    MTHREAD_REQUIRE(out.has_value() && *out == 7);
    const auto closed = pool.close();
    MTHREAD_REQUIRE(closed.has_value());

    std::println("mthread install consumer OK ({}.{}.{})", ver.major, ver.minor, ver.patch);
    return 0;
}
