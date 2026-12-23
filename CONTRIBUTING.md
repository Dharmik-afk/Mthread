# Contributing to Mthread

## Module & Header Hygiene

1. **Strict `import std;`**: Every `.cppm` and `.cpp` translation unit uses `import std;` exclusively. Never use `import std.compat;` or `#include` standard C/C++ headers in `.cppm` module interfaces.
2. **Global Module Fragment Quarantine**:
   - OS headers (`<liburing.h>`, `<sys/epoll.h>`, `<sys/event.h>`, `<winsock2.h>`, `<pthread.h>`, `<sched.h>`, `<numa.h>`, `<intrin.h>`, `<string.h>`) are permitted **only** inside the Global Module Fragment (`module;`) of `PRIVATE` `.cpp` implementation units.
   - Public `.cppm` interfaces may `#include <mthread/macros.hpp>` inside their Global Module Fragment (`module;`) solely for preprocessor macros (`MTHREAD_*_API`, `MTHREAD_ASSERT`, `MTHREAD_CO_TRY`, `MTHREAD_CO_TRY_VOID`). `macros.hpp` must never include any standard or OS headers.
3. **Transitive `mthread.core`**: Every public sub-module above `mthread.core` must `export import mthread.core;` so core vocabulary types and `MTHREAD_ASSERT` hooks are always visible to consumers.
4. **Explicit `inline` Discipline**: In C++20/23 module interfaces, member functions defined inside a class body are **not** implicitly `inline`. Every non-template, non-`constexpr` function defined in-class inside `.cppm` (e.g., `std_stop_bridge`, hot fast paths such as `spinlock::lock()`, `eventcount::notify_one()`, `task_budget::consume()`) must carry explicit `inline` to avoid hidden-visibility linker errors under `BUILD_SHARED_LIBS=ON` and cross-TU call overhead.
5. **RTTI-Safe Core Interfaces**: Library targets build with `-fno-rtti` under `MTHREAD_NO_EXCEPTIONS=ON`, while `mtest` unit tests compile with RTTI enabled. Exported extensible interfaces in `mthread.core` (such as `clock_source` / `clock_source_base`) use explicit non-virtual ops tables instead of `virtual` + `typeinfo`.

## Formatting, Layout Audit & Linting

Build module BMIs before running `clang-tidy`:

```bash
cmake --preset dev
cmake --build --preset dev
clang-tidy --warnings-as-errors='*' -p build/dev \
  src/mthread/core/core.cpp \
  src/mthread/core/detail_arch.cpp \
  src/mthread/core/stop_token.cpp \
  src/mthread/core/context.cpp \
  src/mthread/diag/diag.cpp \
  src/mthread/mthread.cpp \
  tests/unit/test_bootstrap.cpp \
  tests/unit/test_layout.cpp \
  tests/unit/test_core.cpp

cmake --preset no-except && cmake --build --preset no-except
clang-tidy --warnings-as-errors='*' -p build/no-except tests/unit/test_no_except_parity.cpp
```

Check formatting and cache-line / module hygiene across the tree:

```bash
find src include tests -type f \( -name '*.cpp' -o -name '*.cppm' -o -name '*.hpp' \) \
  | xargs clang-format --dry-run --Werror
python3 scripts/check_cache_lines.py
```
