# Contributing to Mthread

## Module & Header Hygiene

1. **Strict `import std;`**: Every `.cppm` and `.cpp` translation unit uses `import std;` exclusively. Never use `import std.compat;` or `#include` standard C/C++ headers in `.cppm` module interfaces.
2. **Global Module Fragment Quarantine**:
   - OS headers (`<liburing.h>`, `<sys/epoll.h>`, `<sys/event.h>`, `<winsock2.h>`, `<pthread.h>`, `<sched.h>`, `<numa.h>`, `<intrin.h>`) are permitted **only** inside the Global Module Fragment (`module;`) of `PRIVATE` `.cpp` implementation units.
   - Public `.cppm` interfaces may `#include <mthread/macros.hpp>` inside their Global Module Fragment (`module;`) solely for preprocessor macros (`MTHREAD_*_API`, `MTHREAD_ASSERT`, `MTHREAD_CO_TRY`, `MTHREAD_CO_TRY_VOID`). `macros.hpp` must never include any standard or OS headers.
3. **Transitive `mthread.core`**: Every public sub-module above `mthread.core` must `export import mthread.core;` so core vocabulary types and `MTHREAD_ASSERT` hooks are always visible to consumers.
4. **Explicit `inline` Discipline**: In C++20/23 module interfaces, member functions defined inside a class body are **not** implicitly `inline`. Every non-template, non-`constexpr` function defined in-class inside `.cppm` must carry explicit `inline` to avoid hidden-visibility linker errors under `BUILD_SHARED_LIBS=ON` and cross-TU call overhead.
5. **RTTI-Safe Core Interfaces**: Library targets build with `-fno-rtti` under `MTHREAD_NO_EXCEPTIONS=ON`, while `mtest` unit tests compile with RTTI enabled. Cross-boundary abstractions (`mthread::fn::unique_fn`, `task_shared_base`, opaque pimpl states) must remain free of `virtual` vtables and `typeinfo`.
6. **Shared-Library ABI Anchors**: Every module with compiled exports (`time`, `fn`, `core`, `sync`, `exec`, `diag`, `mthread`) defines its `mthread::abi::*_abi_version()` anchor in a separate `.cpp` unit rather than `module :private;`, matching GCC 15+ constraints and ensuring Windows `BUILD_SHARED_LIBS=ON` emits valid `.lib` import libraries.

## Formatting, Layout Audit, Version Sync & Linting

Use the helper scripts under `scripts/` (all are read-only by default and require Python 3.10+):

```bash
# Configure, build, and test (build module BMIs before running clang-tidy)
python3 scripts/Verify.py --quick         # dev preset
python3 scripts/Verify.py --full          # dev, release, asan, no-except, release-shared, no-diag, install, examples
python3 scripts/Verify.py --status        # read-only repo, build-dir, and toolchain summary

# Run clang-tidy in parallel (auto-discovers tracked .cpp/.cc/.cxx units via git ls-files, routes dev/no-except/bench/fuzz, --warnings-as-errors='*')
python3 scripts/RunTidy.py --changed      # changed C++ files only
python3 scripts/RunTidy.py                # all tracked C++ units (excludes compile_fail/, install_consumer/, and .cppm)

# Check text hygiene (.editorconfig/.gitattributes) and clang-format (major version 21; --fix repairs in place; supports --dry-run)
python3 scripts/CheckHygiene.py

# Cache-line & .cppm module hygiene audit, and VERSION-to-docs sync check
python3 scripts/CheckCacheLines.py
python3 scripts/CheckVersionSync.py
```
