module;
#include <mthread/macros.hpp>

export module mthread.sync:sharded_counter;

import std;
import mthread.core;

export namespace mthread::sync::detail {

struct sharded_counter_state;

} // namespace mthread::sync::detail

export namespace mthread {

class sharded_counter {
public:
    MTHREAD_SYNC_API sharded_counter();
    inline ~sharded_counter() noexcept = default;

    sharded_counter(const sharded_counter&) = delete;
    sharded_counter& operator=(const sharded_counter&) = delete;

    inline sharded_counter(sharded_counter&&) noexcept = default;
    inline sharded_counter& operator=(sharded_counter&&) noexcept = default;

    MTHREAD_SYNC_API void add(std::int64_t delta = 1) noexcept;
    // Eventually consistent relaxed sum across shards.
    [[nodiscard]] MTHREAD_SYNC_API std::int64_t load() const noexcept;
    // Eventually consistent relaxed sum-and-reset across shards (useful for metrics flushing).
    [[nodiscard]] MTHREAD_SYNC_API std::int64_t take() noexcept;

private:
    std::shared_ptr<sync::detail::sharded_counter_state> state_;
};

} // namespace mthread
