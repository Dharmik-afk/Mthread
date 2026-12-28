module;
#include <mthread/macros.hpp>

export module mthread.os;

import std;
import mthread.fn;

export namespace mthread::os {

MTHREAD_OS_API void set_spawn_failure_countdown_for_test(int successes_before_failure) noexcept;
MTHREAD_OS_API bool set_current_thread_affinity(std::size_t worker_index,
                                                std::size_t core_offset = 0,
                                                std::size_t core_count = 0) noexcept;

class os_thread {
public:
    inline os_thread() noexcept = default;
    MTHREAD_OS_API ~os_thread();

    os_thread(const os_thread&) = delete;
    os_thread& operator=(const os_thread&) = delete;

    inline os_thread(os_thread&& other) noexcept : impl_(std::exchange(other.impl_, nullptr)) {}

    inline os_thread& operator=(os_thread&& other) noexcept {
        if (this != &other) {
            reset();
            impl_ = std::exchange(other.impl_, nullptr);
        }
        return *this;
    }

    [[nodiscard]] inline bool joinable() const noexcept { return impl_ != nullptr; }
    [[nodiscard]] MTHREAD_OS_API bool is_current_thread() const noexcept;
    [[nodiscard]] MTHREAD_OS_API bool start(fn::unique_fn<void() noexcept> fn) noexcept;
    MTHREAD_OS_API void join() noexcept;
    MTHREAD_OS_API void detach() noexcept;
    MTHREAD_OS_API void reset() noexcept;

private:
    struct impl;
    impl* impl_{nullptr};
};

} // namespace mthread::os
