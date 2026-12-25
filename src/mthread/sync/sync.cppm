module;
#include <mthread/macros.hpp>

export module mthread.sync;

export import mthread.core;
export import :lock;
export import :rw_lock;
export import :guarded;
export import :limit;
export import :latch;
export import :barrier;
export import :sharded_counter;
export import :queue;
export import :event;

export namespace mthread::sync::detail {

[[nodiscard]] MTHREAD_SYNC_API int sync_abi_version() noexcept;

} // namespace mthread::sync::detail
