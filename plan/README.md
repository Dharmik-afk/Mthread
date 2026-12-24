# Mthread Project Plan

This directory stores the authoritative engineering roadmap, C++23 modules-first architecture specification, promotion gates, and implementation conventions for **Mthread**.

## Documents

- [Release Roadmap (`v0.0.1` – `v1.0.0`) & Promotion Gates](roadmap.md)
- [Modules-First C++23 Architecture Blueprint](architecture.md)
- [CMake 4.5, Toolchain, Testing & Verification Guide](implementation-guide.md)

## Milestone Tracker

| Version | Milestone | Status | Git Ref |
|---|---|---|---|
| `v0.0.1` | Bootstrap & `import std;` Proof-of-Life | Completed & Verified Locally | `v0.0.1` (`5e0b651`) |
| `v0.0.2-alpha` | Initial Core Foundations Prerelease (superseded by `v0.1.0` API rework) | Prerelease Tag | `v0.0.2-alpha` (`060eec0`) |
| `v0.1.0` | Reworked Public API, Sync, Worker Pool & Examples (`mthread.core`, `mthread.sync`, `mthread.exec`, `mthread.diag`, `examples/`) | Completed & Verified Locally | `v0.1.0` |
| `v0.1.1-beta` | Unified Public API (`deadline`, `stopwatch`, `guarded<T>`, `scope`, `_in`/`try_hold`, move-only handles, `MTHREAD_REQUIRE`, `os_thread`) | Completed & Verified Locally | `v0.1.1-beta` |
| `v0.1.5` | Sync Extensions, Work-Stealing Pool, Eventcount & Thread Affinity | Planned | — |
| `v0.2.0` | Slab Allocator, EBR & Lock-Free Channels (`mthread.memory`, `mthread.sync`) | Planned | — |
| `v0.2.5` | Hazard Pointers & Simulation Core (`mthread.memory`, `mthread.sim`) | Planned | — |
| `v0.3.0` | C++23 Coroutines & Structured Scopes (`mthread.coro`) | Planned | — |
| `v0.3.5` | Async Synchronization, Strands & Cooperative Budgeting | Planned | — |
| `v0.4.0` | Composable Async Combinators (`when_all`, `when_any`, `then`) | Planned | — |
| `v0.5.0` | Deterministic Simulation Fault Injection & CI Sweep | Planned | — |
| `v0.5.5` | Timing Wheel, Exported I/O Driver & Linux Proactor Core | Planned | — |
| `v0.6.0` | Cross-Platform Async Networking (`tcp`, `udp`, `dns`, `signal`) | Planned | — |
| `v0.6.5` | Async Files, IPC & Subprocesses | Planned | — |
| `v0.7.0` | Data Parallelism & Task Dependency Graphs (`mthread.par`) | Planned | — |
| `v0.8.0` | Diagnostics, Fuzzing & Debugger Tooling | Planned | — |
| `v0.9.0` | Release Candidate — API Freeze, Docs & Packaging | Planned | — |
| `v1.0.0` | General Availability & Stability Guarantee | Planned | — |

## Promotion Gates Summary

Progressive promotion gates enforced by milestone scope:
1. **Module Hygiene** (`v0.1.0+`: no OS headers outside GMFs; no private details exported)
2. **Memory & Thread Safety** (`v0.1.0+`: ASan, UBSan, LSan, TSan where supported)
3. **Weak-Memory Correctness** (`v0.1.5+`: GenMC + ARM64 CI runners)
4. **Exception-Free Parity** (`v0.1.0+`: target-scoped `-fno-exceptions -fno-rtti`)
5. **Cache-Line Discipline** (`v0.1.0+`: `static_assert` offsets + `scripts/check_cache_lines.py`)
6. **Deterministic Replay** (`v0.2.5+`: `tests/sim/` 64-bit `--seed` sweep)
