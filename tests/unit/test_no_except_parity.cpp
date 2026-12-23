#include <mthread/macros.hpp>

import std;
import mthread;

static_assert(MTHREAD_NO_EXCEPTIONS == 1);

int main() {
    const auto ver = mthread::library_version();
    MTHREAD_ASSERT(ver.major == MTHREAD_VERSION_MAJOR);
    MTHREAD_ASSERT(ver.minor == MTHREAD_VERSION_MINOR);
    MTHREAD_ASSERT(ver.patch == MTHREAD_VERSION_PATCH);
    MTHREAD_ASSERT(ver.string == std::string_view{MTHREAD_VERSION_STRING});

    if (mthread::detail::umbrella_abi_version() <= 0) {
        return 1;
    }
    return 0;
}
