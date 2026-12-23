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
    return mthread::errc::misuse;
}
void cf_run() {
    cf_check();
}

#elif defined(MTHREAD_CF_BARE_INT_ERROR)
void cf_run() {
    [[maybe_unused]] mthread::error err{42};
}

#elif defined(MTHREAD_CF_IGNORED_TASK)
void cf_run() {
    mthread::run([] {});
}

#elif defined(MTHREAD_CF_COPY_STOP_HOOK)
void cf_run() {
    mthread::stop_source src;
    auto h1 = src.token().on_request([]() noexcept {});
    [[maybe_unused]] auto h2 = h1;
}

#elif defined(MTHREAD_CF_COPY_LOCK_GUARD)
void cf_run() {
    auto lk = mthread::make_lock();
    auto g1 = lk.hold().value();
    [[maybe_unused]] auto g2 = g1;
}

#elif defined(MTHREAD_CF_COPY_LIMIT_GUARD)
void cf_run() {
    auto lim = mthread::make_limit(1).value();
    auto g1 = lim.hold().value();
    [[maybe_unused]] auto g2 = g1;
}

#elif defined(MTHREAD_CF_THROWING_STOP_CALLBACK)
void cf_throwing() noexcept(false) {}
void cf_run() {
    mthread::stop_source src;
    [[maybe_unused]] auto h = src.token().on_request(cf_throwing);
}

#elif defined(MTHREAD_CF_UNITLESS_SLEEP)
void cf_run() {
    mthread::stop_token tok;
    [[maybe_unused]] bool ok = tok.sleep(250);
}

#elif defined(MTHREAD_CF_UNITLESS_RUN_AFTER)
void cf_run() {
    auto pool = mthread::workers(1).value();
    [[maybe_unused]] auto t = pool.run_after(250, [] {});
}

#elif defined(MTHREAD_CF_UNITLESS_RUN_EVERY)
void cf_run() {
    auto pool = mthread::workers(1).value();
    [[maybe_unused]] auto t = pool.run_every(250, [] {});
}

#elif defined(MTHREAD_CF_MIXED_CLOCK_RUN_AT)
void cf_run() {
    auto pool = mthread::workers(1).value();
    [[maybe_unused]] auto t = pool.run_at(std::chrono::system_clock::now(), [] {});
}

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
