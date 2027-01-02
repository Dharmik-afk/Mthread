# Mthread Project Plan

This directory holds the four canonical engineering planning documents for **Mthread**, plus archived historical design records under `archive/`.

## Documents

- [Release Roadmap (`v0.0.1` – `v1.0.0`)](roadmap.md) — **single source of truth** for versioning policy, API conventions, [`mthread.manager` Design Charter & M1–M9 track](roadmap.md#mthreadmanager-design-charter-decision-15), proposed public APIs, additive `errc` and CMake option plans, design decisions, milestone exit gates, and mandatory promotion gates.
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
    V020["Wave 1A: v0.2.0\nSync Ext, Work-Stealing\n& put_in Normalization"]
    V030["Wave 1B: v0.3.0\nMemory, Channels, Ergonomics\n& Manager M1-M2"]
    V040["Wave 2: v0.4.0\nSim Core, Fault Injection\n& sim_manager (M3)"]
    V050["Wave 3: v0.5.0–v0.5.3 (Current)\nCoroutines, Async Sync,\nCombinators & Manager M4"]
    V054["v0.5.4 (Planned Patch)\nBugfixes, Races, UAFs,\nPerf & Dead Exports"]
    V060["v0.6.0 (Planned)\nClean-Code Rewrite,\nMonolith Splits & API Rework"]
    V070["Wave 4: v0.7.0\nTiming Wheel, IO Driver, Net,\nFiles, IPC, Process & Manager M5"]
    V080["Wave 5: v0.8.0\nData Parallelism, Task Graphs,\nsync::lock_all & Manager M6"]
    V090["Wave 6: v0.9.0\nDiagnostics, Fuzzing,\nManager M7 & opt. M8"]
    V0100["Wave 7: v0.10.0\nRC: API Freeze, Docs,\nPackaging & Manager M9"]
    V100["Wave 8: v1.0.0\nGeneral Availability"]

    V011 --> V020
    V020 --> V030
    V020 --> V040
    V030 --> V050
    V040 --> V050
    V050 --> V054
    V054 --> V060
    V060 --> V070
    V020 --> V080
    V070 --> V090
    V080 --> V090
    V090 --> V0100
    V0100 --> V100
```

Parallelizable tracks: `v0.4.0` (`mthread.sim`) progressed alongside `v0.3.0` (`mthread.memory` / lock-free channels), and `v0.8.0` (`mthread.par`) depends only on `v0.2.0` (with M6 requiring `v0.3.0-beta.3`).

## Milestone Tracker

| Version | Wave | Milestone | Depends On | Status | Git Ref |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `v0.0.1` | Done | Bootstrap & `import std;` Proof-of-Life | — | Completed & Verified Locally | `v0.0.1` (`5e0b651`) |
| `v0.0.2-alpha` | Superseded | Initial Core Foundations Prerelease (superseded by `v0.1.0`) | `v0.0.1` | Prerelease Tag | `v0.0.2-alpha` (`060eec0`) |
| `v0.1.0` | Done | Reworked Public API, Sync, Worker Pool & Examples | `v0.0.1` | Completed & Verified Locally | `v0.1.0` (`ab50cb2`) |
| `v0.1.1` | Done | Unified Public API (`deadline`, `stopwatch`, `guarded<T>`, `scope`, move-only handles) | `v0.1.0` | Completed & Released | `v0.1.1` (`2232090`) |
| `v0.2.0` | Wave 1A | Sync Extensions, Work-Stealing Pool, Affinity, `stacktrace` & `queue::put_in` Normalization | `v0.1.1` | Completed & CI Verified (16/16 jobs green incl. TLC & GenMC `v0.20.0`) | `v0.2.0` (`3ff91ca`, polish `c4ebd76`, initial CI green `9c108fa`) |
| `v0.3.0` | Wave 1B | API Ergonomics (`#10`–`#14`), Slab Allocator, EBR, Hazard Pointers, `errc::would_block`, Split Channels & Manager M1–M2 (`mthread.manager`) | `v0.2.0` | Completed & CI Verified (16/16 jobs green incl. TLC, GenMC `v0.20.0`, TSan) | `v0.3.0` (`b8ad436`, docs `8624807`) |
| `v0.4.0` | Wave 2 | Deterministic Simulation Core, Fault Injection & `sim_manager` (M3) (`mthread.sim`) | `v0.2.0` *(M3: `v0.3.0-beta.2`)* | Tagged on `origin/main` | `v0.4.0` (`67aa3e8`) |
| `v0.5.0` | Wave 3 | Coroutines, Structured Scopes, Async Sync, Strands, Combinators, Pre-M4 Fixes, Examples `01`–`08` & Manager M4 (`mthread.coro`) | `v0.3.0`, `v0.4.0` | Completed & CI Verified (16/16 jobs green on `78738c3`) | `v0.5.0` (`78738c3`) |
| `v0.5.1` | Wave 3 | Patch: `mthread.coro` dropped-timer wakeups, intrusive `nothrow` `timer_cell_ptr`, waiter unlink UAF fix, rejected-submit drop guard & `manager::stop()` ordering | `v0.5.0` | Completed & CI Verified (16/16 jobs green on `09dac61`) | `v0.5.1` (`c652990`, code `09dac61`) |
| `v0.5.2` | Wave 3 | Patch: intrusive `async_scope_state` refcounts (TSan), `clang-tidy` optional-access guard, `main`/`dev` workflow with Repository Rulesets & fast `dev` CI presets | `v0.5.1` | Completed & CI Verified (16/16 jobs green on `d087675`) | `v0.5.2` (`873abd9`) |
| `v0.5.3` | Wave 3 *(Current)* | Patch: `mthread.manager` `stop()`/admission cancellation race fix & M2 cancellation test stabilization | `v0.5.2` | Release Candidate (`main` 16/16 CI gate) | `v0.5.3` |
| `v0.5.4` | Wave 3 | Patch: strictly non-breaking bugfixes (deadlocks, lost-error race, UAF-on-OOM, dangling `strand*`, `dropped` thunks, `sim_manager` silent `ok()`/stop-link/overflow, `sharded_counter` bouncing, TLS leaks, dead exports) | `v0.5.3` | Planned | — |
| `v0.6.0` | Cleanup | Clean-Code Architecture Rewrite (`schedule_handle`, unified `basic_manager.hpp`, `lock_order.hpp`, `submit_scope`, `cancellable_wait_queue`), Monolith Splits, `result<T>` `try_*`/`run*`, Manual-Equivalence & Gate #9 | `v0.5.4` | Planned | — |
| `v0.7.0` | Wave 4 | Timing Wheel, I/O Driver, Networking, Files, IPC, Processes & Manager M5 (`mthread.io`, `mthread.sim.io`) | `v0.4.0`, `v0.6.0` | Planned | — |
| `v0.8.0` | Wave 5 | Data Parallelism, Task Graphs, `sync::lock_all` & Manager M6 (`mthread.par`) | `v0.2.0` *(M6: `v0.3.0-beta.3`)* | Planned | — |
| `v0.9.0` | Wave 6 | Diagnostics (`deadlock`, `metrics`), Fuzzing, Debugger Tooling, Manager M7 & opt. M8 | `v0.7.0`, `v0.8.0` | Planned | — |
| `v0.10.0` | Wave 7 | Release Candidate — API & Manager M9 Freeze (`v0.10.0-rc.1`), Docs & Packaging | `v0.9.0` | Planned | — |
| `v1.0.0` | Wave 8 | General Availability & Stability Guarantee | `v0.10.0` | Planned | — |

## Promotion Gates Summary

Full gate definitions and blocking criteria live in [roadmap.md](roadmap.md#mandatory-promotion-gates):

- **Module Hygiene** (`v0.1.0+`), **Memory & Thread Safety** (`v0.1.0+`), **Exception-Free Parity** (`v0.1.0+`), and **Cache-Line Discipline** (`v0.1.0+`)
- **Weak-Memory Correctness** (`v0.2.0+`: GenMC + ARM64 CI)
- **Manual Parity** (`v0.3.0+`, from M1: `test_manager_parity.cpp`, `scripts/check_manager_imports.py`, `compile_fail` `manager_private_*`)
- **Deterministic Replay** (`v0.4.0+`: `tests/sim/` 64-bit `--seed` sweep)
- **Manager Shutdown Determinism** (`v0.4.0+`, from M3: `tests/sim/` `close` / `stop` / `shutdown_in` race sweep)
- **Readability & Complexity** (`v0.6.0+`: `.clang-tidy` cognitive complexity + `scripts/CheckHygiene.py` `.cppm` LOC/detail-leak budgets)
