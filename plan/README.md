# Mthread Project Plan

This directory holds the four canonical engineering planning documents for **Mthread**, plus archived historical design records under `archive/`.

## Documents

- [Release Roadmap (`v0.0.1` – `v1.0.0`)](roadmap.md) — **single source of truth** for versioning policy, API conventions, proposed public APIs, additive `errc` and CMake option plans, design decisions, milestone exit gates, and mandatory promotion gates.
- [Architecture Blueprint](architecture.md) — implemented and planned repository tree, subsystem rationale, module/pimpl/lock-ordering invariants.
- [Implementation & Verification Guide](implementation-guide.md) — CMake 4.5+ module rules, toolchain probe findings, wiring rules, and standard verification commands.
- **Archive:**
  - [v0.1.1 API Update](archive/v0.1.1-api-update.md) — historical specification implemented in `v0.1.1`.
  - [v0.2.0 Release Summary](archive/v0.2.0-release-summary.md) — Wave 1A release record, module refactor summary, and deferred `v0.3.0` API-ergonomics decisions.

## Dependency-Ordered Timeline

Planned work is grouped into cohesive SemVer `0.MINOR.0` waves with no calendar or duration estimates. `0.MINOR.PATCH` (`PATCH >= 1`) is reserved strictly for bugfixes, docs, and non-breaking updates (see [roadmap.md](roadmap.md)).

```mermaid
flowchart LR
    V011["v0.1.1\nUnified Public API"]
    V020["Wave 1A: v0.2.0 (Current)\nSync Ext, Work-Stealing\n& put_in Normalization"]
    V030["Wave 1B: v0.3.0\nMemory Reclamation, Channels\n& API Ergonomics"]
    V040["Wave 2: v0.4.0\nSim Core & Fault Injection"]
    V050["Wave 3: v0.5.0\nCoroutines, Async Sync\n& Combinators"]
    V060["Wave 4: v0.6.0\nTiming Wheel, IO Driver,\nNet, Files, IPC & Process"]
    V070["Wave 5: v0.7.0\nData Parallelism\n& Task Graphs"]
    V080["Wave 6: v0.8.0\nDiagnostics, Fuzzing\n& Debugger Tooling"]
    V090["Wave 7: v0.9.0\nRC: API Freeze, Docs\n& Packaging"]
    V100["Wave 8: v1.0.0\nGeneral Availability"]

    V011 --> V020
    V020 --> V030
    V020 --> V040
    V030 --> V050
    V040 --> V050
    V040 --> V060
    V050 --> V060
    V020 --> V070
    V060 --> V080
    V070 --> V080
    V080 --> V090
    V090 --> V100
```

Parallelizable tracks: `v0.4.0` (`mthread.sim`) can progress alongside `v0.3.0` (`mthread.memory` / lock-free channels), and `v0.7.0` (`mthread.par`) depends only on `v0.2.0`.

## Milestone Tracker

| Version | Wave | Milestone | Depends On | Status | Git Ref |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `v0.0.1` | Done | Bootstrap & `import std;` Proof-of-Life | — | Completed & Verified Locally | `v0.0.1` (`5e0b651`) |
| `v0.0.2-alpha` | Superseded | Initial Core Foundations Prerelease (superseded by `v0.1.0`) | `v0.0.1` | Prerelease Tag | `v0.0.2-alpha` (`060eec0`) |
| `v0.1.0` | Done | Reworked Public API, Sync, Worker Pool & Examples | `v0.0.1` | Completed & Verified Locally | `v0.1.0` (`ab50cb2`) |
| `v0.1.1` | Done | Unified Public API (`deadline`, `stopwatch`, `guarded<T>`, `scope`, move-only handles) | `v0.1.0` | Completed & Released | `v0.1.1` (`2232090`) |
| `v0.2.0` | Wave 1A | Sync Extensions, Work-Stealing Pool, Affinity, `stacktrace` & `queue::put_in` Normalization | `v0.1.1` | Committed Locally (`v0.2.0`; TLC/GenMC CI pending) | `v0.2.0-alpha.1` (`e09193e`) |
| `v0.3.0` | Wave 1B | Slab Allocator, EBR, Hazard Pointers, `errc::would_block`, Split Channels & Deferred API Ergonomics | `v0.2.0` | Planned | — |
| `v0.4.0` | Wave 2 | Deterministic Simulation Core & Fault Injection (`mthread.sim`) | `v0.2.0` | Planned | — |
| `v0.5.0` | Wave 3 | Coroutines, Structured Scopes, Async Sync, Strands & Combinators (`mthread.coro`) | `v0.3.0`, `v0.4.0` | Planned | — |
| `v0.6.0` | Wave 4 | Timing Wheel, I/O Driver, Networking, Files, IPC & Processes (`mthread.io`, `mthread.sim.io`) | `v0.4.0`, `v0.5.0` | Planned | — |
| `v0.7.0` | Wave 5 | Data Parallelism & Task Dependency Graphs (`mthread.par`) | `v0.2.0` | Planned | — |
| `v0.8.0` | Wave 6 | Diagnostics (`deadlock`, `metrics`), Fuzzing & Debugger Tooling | `v0.6.0`, `v0.7.0` | Planned | — |
| `v0.9.0` | Wave 7 | Release Candidate — API Freeze (`v0.9.0-rc.1`), Docs & Packaging | `v0.8.0` | Planned | — |
| `v1.0.0` | Wave 8 | General Availability & Stability Guarantee | `v0.9.0` | Planned | — |

## Promotion Gates Summary

Full gate definitions and blocking criteria live in [roadmap.md](roadmap.md#mandatory-promotion-gates):

- **Module Hygiene** (`v0.1.0+`), **Memory & Thread Safety** (`v0.1.0+`), **Exception-Free Parity** (`v0.1.0+`), and **Cache-Line Discipline** (`v0.1.0+`)
- **Weak-Memory Correctness** (`v0.2.0+`: GenMC + ARM64 CI)
- **Deterministic Replay** (`v0.4.0+`: `tests/sim/` 64-bit `--seed` sweep)
