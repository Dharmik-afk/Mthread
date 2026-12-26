module;
#include <mthread/macros.hpp>

export module mthread.exec;

export import mthread.core;
export import :task;
export import :scope;
export import :worker_pool;

export namespace mthread::abi {

[[nodiscard]] MTHREAD_EXEC_API int exec_abi_version() noexcept;

} // namespace mthread::abi
