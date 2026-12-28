module;
#include <mthread/macros.hpp>

export module mthread.manager;

export import mthread.core;
export import mthread.sync;
export import mthread.exec;
export import :topology;
export import :options;
export import :tracking;
export import :admission;
export import :shutdown;
export import :runtime;

export namespace mthread::abi {

[[nodiscard]] MTHREAD_MANAGER_API int manager_abi_version() noexcept;

} // namespace mthread::abi
