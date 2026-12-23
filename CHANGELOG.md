# Changelog

All notable changes to Mthread are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.0.1] - 2026-12-23

### Added
- Root `VERSION` single source of truth (`0.0.1`) and repository hygiene files (`.gitignore`, `.gitattributes`, `.editorconfig`, `.clang-format`, `.clang-tidy`, `LICENSE`, `CONTRIBUTING.md`, `SECURITY.md`, `tsan.supp`).
- CMake 4.5+ Ninja-only module build system (`CMakeLists.txt`, `CMakePresets.json`, `cmake/` modules).
- Macro-only `include/mthread/macros.hpp` and configured `version.hpp`.
- Bootstrap `mthread.core` and umbrella `mthread` C++23 modules (`import std;`).
- Mtest + CTest bootstrap verification and GitHub Actions `ci-matrix.yml` / `ci-sanitizers.yml` workflows.
