# Contributing to Mthread

## Module & Header Hygiene

1. **Strict `import std;`**: Every `.cppm` and `.cpp` translation unit uses `import std;` exclusively. Never use `import std.compat;` or `#include` standard C/C++ headers in `.cppm` module interfaces.
2. **Global Module Fragment Quarantine**:
   - OS headers (`<liburing.h>`, `<sys/epoll.h>`, `<sys/event.h>`, `<winsock2.h>`, `<pthread.h>`, `<sched.h>`, `<numa.h>`) are permitted **only** inside the Global Module Fragment (`module;`) of `PRIVATE` `.cpp` implementation units.
   - Public `.cppm` interfaces may `#include <mthread/macros.hpp>` inside their Global Module Fragment (`module;`) solely for preprocessor macros (`MTHREAD_*_API`, `MTHREAD_ASSERT`, `MTHREAD_CO_TRY`). `macros.hpp` must never include any standard or OS headers.
3. **Transitive `mthread.core`**: Every public sub-module above `mthread.core` must `export import mthread.core;` so core vocabulary types and `MTHREAD_ASSERT` hooks are always visible to consumers.
4. **Explicit `inline` Discipline**: In C++20/23 module interfaces, member functions defined inside a class body are **not** implicitly `inline`. Every hot non-template fast-path method defined inside a class in `.cppm` (e.g., `spinlock::lock()`, `eventcount::notify_one()`, `task_budget::consume()`) must carry explicit `inline` to prevent cross-translation-unit call overhead.

## Formatting & Linting

Build module BMIs before running `clang-tidy`:

```bash
cmake --preset dev
cmake --build --preset dev
clang-tidy -p build/dev tests/unit/test_bootstrap.cpp
```

Check formatting across the tree:

```bash
find src include tests -type f \( -name '*.cpp' -o -name '*.cppm' -o -name '*.hpp' \) \
  | xargs clang-format --dry-run --Werror
```
