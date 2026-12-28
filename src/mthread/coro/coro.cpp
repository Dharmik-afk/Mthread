module;
#include <mthread/macros.hpp>

module mthread.coro;

namespace mthread::abi {

int coro_abi_version() noexcept {
    return (MTHREAD_VERSION_MAJOR * 10000) + (MTHREAD_VERSION_MINOR * 100) + MTHREAD_VERSION_PATCH;
}

} // namespace mthread::abi
