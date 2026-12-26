module;
#include <mthread/macros.hpp>

export module mthread.diag;

export import mthread.core;
export import mthread.exec;
export import :stacktrace;
export import :formatters;

export namespace mthread::diag::detail {

[[nodiscard]] MTHREAD_DIAG_API int diag_abi_version() noexcept;

} // namespace mthread::diag::detail
