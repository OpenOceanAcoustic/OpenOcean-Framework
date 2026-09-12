# PBE-1 Status

Date: 2026-07-17

## Status Vocabulary

- `Pending`: no implementation evidence yet.
- `Implementing`: code or documentation work is active.
- `Verified`: phase-specific automated gates passed.
- `Production Closed`: all phase gates, coverage, soak, and release gates passed.

## Phase Ledger

| Phase | Status | Evidence | Blocking follow-up |
| --- | --- | --- | --- |
| PBE-00 Governance | Verified | [2026-07-12 baseline](BASELINE_2026-07-12.md): Debug/Coverage 73/73, line 86.4%, repeatability/resource samples | None |
| PBE-01 Trace Foundation | Verified | [2026-07-12 trace evidence](../../后M20开发日志/2026-07-12_PBE1_Trace_Foundation.md): Debug/Coverage 75/75, trace lines 95.68%, standard overhead 1.963% | Sanitizer runtime and LCOV branch collection remain release gates |
| PBE-02 Reliability Gate | Implementing | [Implementation evidence](../../后M20开发日志/2026-07-12_PBE1_Reliability_Gate.md): 78/78 Debug/Coverage tests, 96.28% new Core lines, certified 60 s smoke, 2284/2284 injected faults, final resources zero | Real 1 h nightly, 8 h release, clang-cl ASAN and WSL UBSAN evidence |
| PBE-03 Asset & Transaction | Implementing | [Implementation evidence](PBE-03_ASSET_TRANSACTION_DESIGN.md): Debug 87/87, Python 21 passed/1 skipped, UI build passed | LCOV line/branch gate intentionally pending |
| PBE-04 Hybrid Scheduler | Implementing | [Design](PBE-04_HYBRID_SCHEDULER_DESIGN.md) and functional evidence: Document/Plan v2, deterministic scheduler, shared DAG/simulation input materialization, external log, checkpoint/restore, Runner/Engine integration, worker v4; 100-run replay passed | LCOV 95%/90% branch and clang-cl ASAN / WSL UBSAN lanes |
| PBE-05 Blueprint Language | Implementing | [Language Design](PBE-05_BLUEPRINT_LANGUAGE_DESIGN.md) and [Composite APKG Design](PBE-05_COMPOSITE_BLUEPRINT_PACKAGING_DESIGN.md): Asset v2, ProgramCompiler, CallFrame, explicit state, static interface dispatch, recursive composite packaging and real OOB browser E2E implemented | LCOV 95%/90% branch and sanitizer certification |
| PBE-06 Debugger | Implementing | Frame-safe stepping, child-frame Step Into, event Watch identity, Snapshot call-stack facts and Engine/AppHost/FastAPI contracts implemented; Debug regression is part of the 100/100 CTest baseline | Real browser debug E2E, deterministic replay, coverage and sanitizer certification |
| PBE-07 Plugin Certification | Implementing | Reusable validator and static/install/health/smoke/resource/fault/full profiles committed; certification tests are part of the 100/100 CTest baseline | Coverage and sanitizer certification; release evidence remains PBE-09 owned |
| PBE-08 Studio Integration | Implementing | Existing project/debug/trace gate plus [Studio Blueprint Authoring Closure](PBE-08_STUDIO_BLUEPRINT_AUTHORING_CLOSURE.md): complete Core flow palette, visible exec/data drag wiring, backend edge deletion, authoritative revision recovery and real OOB true/false SHD browser acceptance | Per-asset viewport persistence, language-contract editor, recovery UX, Trace virtualization, coverage and sanitizer certification |
| PBE-09 Release Certification | Implementing; PBE-09A Portable Alpha Verified; Repository Split Gate local verification passed | [PBE-09A report](PBE-09A_PORTABLE_RELEASE_HARDENING.md) and [Repository Split Gate](PBE-09_REPOSITORY_SPLIT_GATE.md): self-contained Windows ZIP plus independently versioned Framework/Service/Studio/Distribution contracts and component lock | Private remote publication and final-lock fresh-clone certification; then PBE-09B coverage/branch, sanitizer, MSVC, 1 h/8 h soak, license and final audit |

## M00-M20 Dual Status

`Baseline Closed` preserves historical acceptance. `Production Closure` tracks
the additional evidence required by PBE-1.

| Milestone range | Baseline | Production Closure | PBE-1 owner |
| --- | --- | --- | --- |
| M00-M01 | Closed | Pending | PBE-00/PBE-02/PBE-09 |
| M02-M04 | Closed | Pending | PBE-03/PBE-05/PBE-07 |
| M05-M07 | Closed | Pending | PBE-01/PBE-03/PBE-04/PBE-06 |
| M08-M09 | Closed | Pending | PBE-02/PBE-07 |
| M10-M11 | Closed | Pending | PBE-01/PBE-03/PBE-06 |
| M12-M13 | Closed | Pending | PBE-04/PBE-05/PBE-07 |
| M14 | Closed as domain boundary | Not a Core blocker | Domain plugin stream |
| M15-M18 | Closed | Pending | PBE-01/PBE-05/PBE-06/PBE-08 |
| M19 | Closed | Pending | PBE-07 |
| M20 | Closed as framework gate | Pending | PBE-02/PBE-09 |

No M00-M20 row may be marked `Production Closed` before PBE-09 records the
complete release evidence.
