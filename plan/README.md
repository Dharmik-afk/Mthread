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
| `v0.0.2` | Core Foundations (`mthread.core`, formatters, layout audit, compile-fail) | Prerelease Tagged (`v0.0.2-alpha`) | `v0.0.2-alpha` |
| `v0.0.3` | Sync Basics & Stacktrace Seed (`mthread.sync`, `mthread.diag`) | Planned | — |
| `v0.1.0` | Baseline Thread Pool & Blocking Separation (`mthread.exec` MVP) | Planned | — |
| `v0.1.5` | Work-Stealing, Eventcount & NUMA Affinity | Planned | — |
| `v0.2.0` | Epoch-Based Reclamation & Lock-Free Channels | Planned | — |
| `v0.2.5` | Slab Allocator, Hazard Pointers & Simulation Core (`mthread.sim`) | Planned | — |
| `v0.3.0` | Coroutines & Structured Concurrency (`mthread.coro`) | Planned | — |
| `v0.3.5` | Async Synchronization, Strands & Cooperative Budgeting | Planned | — |
| `v0.4.0` | Bounded P2300-Aligned Senders & Combinators | Planned | — |
| `v0.5.0` | Deterministic Simulation Fault Injection & CI Sweep | Planned | — |
| `v0.5.5` | Timing Wheel, Exported I/O Driver & Linux Proactor Core | Planned | — |
| `v0.6.0` | Cross-Platform Async Networking (`tcp`, `udp`, `dns`, `signal`) | Planned | — |
| `v0.6.5` | Async Files, IPC & Subprocesses | Planned | — |
| `v0.7.0` | Data Parallelism & Task Dependency Graphs (`mthread.par`) | Planned | — |
| `v0.8.0` | Diagnostics, Fuzzing & Debugger Tooling | Planned | — |
| `v0.9.0` | Release Candidate — API Freeze, Docs & Packaging | Planned | — |
| `v1.0.0` | General Availability & Stability Guarantee | Planned | — |

## Mandatory Promotion Gates Summary

From `v0.1.0` onward, no milestone tag is cut unless all six gates pass:
1. **Module Hygiene** (no OS headers outside GMFs; no private details exported)
2. **Memory & Thread Safety** (ASan, UBSan, LSan, TSan)
3. **Weak-Memory Correctness** (GenMC + ARM64 CI runners)
4. **Exception-Free Parity** (target-scoped `-fno-exceptions -fno-rtti`)
5. **Cache-Line Discipline** (`static_assert` offsets + `scripts/check_cache_lines.py`)
6. **Deterministic Replay** (`tests/sim/` 64-bit `--seed` sweep)
