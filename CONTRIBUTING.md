# Contributing to Mthread

## Module & Header Hygiene

1. **Strict `import std;`**: Every `.cppm` and `.cpp` translation unit uses `import std;` exclusively. Never use `import std.compat;` or `#include` standard C/C++ headers in `.cppm` module interfaces.
2. **Global Module Fragment Quarantine**:
   - OS headers (`<liburing.h>`, `<sys/epoll.h>`, `<sys/event.h>`, `<winsock2.h>`, `<pthread.h>`, `<sched.h>`, `<numa.h>`, `<intrin.h>`) are permitted **only** inside the Global Module Fragment (`module;`) of `PRIVATE` `.cpp` implementation units.
   - Public `.cppm` interfaces may `#include <mthread/macros.hpp>` inside their Global Module Fragment (`module;`) solely for preprocessor macros (`MTHREAD_*_API`, `MTHREAD_ASSERT`, `MTHREAD_CO_TRY`, `MTHREAD_CO_TRY_VOID`). `macros.hpp` must never include any standard or OS headers.
3. **Transitive `mthread.core`**: Every public sub-module above `mthread.core` must `export import mthread.core;` so core vocabulary types and `MTHREAD_ASSERT` hooks are always visible to consumers.
4. **Explicit `inline` Discipline**: In C++20/23 module interfaces, member functions defined inside a class body are **not** implicitly `inline`. Every non-template, non-`constexpr` function defined in-class inside `.cppm` must carry explicit `inline` to avoid hidden-visibility linker errors under `BUILD_SHARED_LIBS=ON` and cross-TU call overhead.
5. **RTTI-Safe Core Interfaces**: Library targets build with `-fno-rtti` under `MTHREAD_NO_EXCEPTIONS=ON`, while `mtest` unit tests compile with RTTI enabled. Cross-boundary abstractions (`core::detail::unique_fn`, `task_shared_base`, opaque pimpl states) must remain free of `virtual` vtables and `typeinfo`.

## Formatting, Layout Audit & Linting

Build module BMIs before running `clang-tidy`:

```bash
cmake --preset dev
cmake --build --preset dev
clang-tidy --warnings-as-errors='*' -p build/dev \
  src/mthread/core/core.cpp \
  src/mthread/core/detail_arch.cpp \
  src/mthread/core/stop.cpp \
  src/mthread/sync/sync.cpp \
  src/mthread/exec/exec.cpp \
  src/mthread/diag/diag.cpp \
  src/mthread/mthread.cpp \
  tests/unit/test_bootstrap.cpp \
  tests/unit/test_layout.cpp \
  tests/unit/test_core.cpp \
  tests/unit/test_sync.cpp \
  tests/unit/test_exec.cpp

cmake --preset no-except && cmake --build --preset no-except
clang-tidy --warnings-as-errors='*' -p build/no-except tests/unit/test_no_except_parity.cpp
```

Check formatting and cache-line / module hygiene across the tree:

```bash
find src include tests examples -type f \( -name '*.cpp' -o -name '*.cppm' -o -name '*.hpp' \) \
  | xargs clang-format --dry-run --Werror
python3 scripts/check_cache_lines.py
```
