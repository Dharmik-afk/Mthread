module;
#include <mthread/macros.hpp>

export module mthread.sync:sharded_counter;

import std;
import mthread.core;

namespace mthread::sync {

struct sharded_counter_state;

MTHREAD_SYNC_API void destroy_sharded_counter_state(sharded_counter_state* state) noexcept;

struct sharded_counter_deleter {
    inline void operator()(sharded_counter_state* state) const noexcept {
        if (state != nullptr) {
            destroy_sharded_counter_state(state);
        }
    }
};

} // namespace mthread::sync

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
    std::unique_ptr<sync::sharded_counter_state, sync::sharded_counter_deleter> state_;
};

} // namespace mthread
