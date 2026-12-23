module;
#include <mthread/macros.hpp>

module mthread.diag;

namespace mthread::diag::detail {

int diag_abi_version() noexcept {
    return (MTHREAD_VERSION_MAJOR * 10000) + (MTHREAD_VERSION_MINOR * 100) + MTHREAD_VERSION_PATCH;
}

} // namespace mthread::diag::detail
