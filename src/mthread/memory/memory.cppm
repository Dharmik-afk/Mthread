module;
#include <mthread/macros.hpp>

export module mthread.memory;

export import mthread.core;
export import :slab;
export import :ebr;
export import :hazard_ptr;

export namespace mthread::abi {

[[nodiscard]] MTHREAD_MEMORY_API int memory_abi_version() noexcept;

} // namespace mthread::abi
