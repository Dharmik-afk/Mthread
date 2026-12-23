# Mthread

A C++23 modules-first (`import std;`) multithreading, structured concurrency, synchronization, and async I/O library built with CMake 4.5+ and Ninja.

## Status

Currently at **v0.0.1** (Bootstrap & `import std;` Proof-of-Life).

## Requirements

- CMake 4.5 or newer
- Ninja or Ninja Multi-Config generator
- C++23 compiler with `import std;` support:
  - Clang 19.1+ (`libc++` or `libstdc++`)
  - GCC 15+ (Linux) / GCC 16+ (macOS)
  - MSVC 14.36+ (Visual Studio 17.6+)

## Quick Build

```bash
cmake --preset dev
cmake --build --preset dev
ctest --preset dev --output-on-failure
```

## License

Licensed under the Apache License v2.0 with LLVM Exceptions. See [LICENSE](LICENSE).
