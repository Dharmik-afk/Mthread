module;
#include <mthread/macros.hpp>

module mthread.core;

import std;

namespace mthread {

task_context& task_context::tls_current() noexcept {
    static thread_local task_context current_ctx{};
    return current_ctx;
}

task_context task_context::current() noexcept {
    return tls_current();
}

thread_context_guard::thread_context_guard(task_context next) noexcept
    : previous_(task_context::tls_current()) {
    task_context::tls_current() = next;
}

thread_context_guard::~thread_context_guard() noexcept {
    task_context::tls_current() = previous_;
}

thread_cancellation_shield::thread_cancellation_shield() noexcept
    : guard_(task_context::current().shielded()) {}

thread_cancellation_shield::~thread_cancellation_shield() noexcept = default;

} // namespace mthread
