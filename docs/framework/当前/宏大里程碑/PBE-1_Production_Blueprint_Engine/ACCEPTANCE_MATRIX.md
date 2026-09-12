# PBE-1 Acceptance Matrix

Date: 2026-07-17

## Per-Slice Gate

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug --output-on-failure
git diff --check
```

Runtime, concurrency, memory, and process changes also require:

```powershell
cmake --build --preset gcc-asan
ctest --preset gcc-asan --output-on-failure
cmake --build --preset gcc-ubsan
ctest --preset gcc-ubsan --output-on-failure
```

## Phase Gates

| Phase | Required evidence | Status |
| --- | --- | --- |
| PBE-00 | [73-test, coverage, repeatability and resource baseline](BASELINE_2026-07-12.md) | Verified |
| PBE-01 | [trace round-trip, corruption rejection, bounded buffers, process/scheduler channels, 1.963% overhead, 95.68% source lines](../../后M20开发日志/2026-07-12_PBE1_Trace_Foundation.md) | Verified; sanitizer/branch release gates recorded |
| PBE-02 | crash/hang/protocol/resource fault matrix, one-hour and eight-hour soak reports | Implementation gate passed; 60 s certified smoke passed; 1 h/8 h and sanitizer certification pending |
| PBE-03 | atomic transaction, stale revision, undo/redo, crash recovery, semantic diff, reference-safe rename | Pending |
| PBE-04 | event ordering, fixed-step domains, external-event replay, pause/resume/checkpoint, 100-run determinism | Functional implementation and 100-run replay passed; coverage and sanitizer certification pending |
| PBE-05 | function graph, nested call, interface dispatch, explicit state, scope and recursion rejection | Implementation present; fresh full functional and coverage evidence pending |
| PBE-06 | breakpoint, node/event stepping, continue, field watch, call stack, process-boundary behavior | Implementing: frame-safe stepping and event Watch repairs are regression-tested; browser E2E, replay, coverage and sanitizer evidence remain open |
| PBE-07 | extend existing static validator with install/health/smoke/fault/resource profiles in an isolated temporary store | Implementing: all functional profiles including candidate-declared fault/full are committed and regression-tested; certification coverage and sanitizer evidence remain open |
| PBE-08 | Studio asset browser, journal actions, live execution state, trace timeline, watch panel | Implementing: real service browser E2E and 500-node/1000-edge functional gate passed; remaining UX, coverage and sanitizer gates remain open |
| PBE-09 | full builds, tests, coverage, sanitizers, soak, product bundle and final audit | Implementing: [PBE-09A Portable Alpha](PBE-09A_PORTABLE_RELEASE_HARDENING.md) Verified; PBE-09B coverage, sanitizer, MSVC, 1 h/8 h soak, license and final audit Pending |

## Quantitative Budgets

| Metric | Gate |
| --- | --- |
| Trace disabled overhead | no more than 1% over PBE-00 median |
| Standard trace overhead | no more than 5% over PBE-00 median |
| PBE-1 new code line coverage | at least 95% |
| PBE-1 new code branch coverage | at least 90% |
| Critical Core chain line coverage | at least 90% |
| Default concurrent runs | 4 |
| Default maximum process workers | 8 |
| Shared artifact budget | 512 MiB |
| Deterministic replay | 100 runs with identical ordering and semantic digests |
| Nightly soak | 1 hour |
| Release soak | 8 hours |

## Safety Invariants

- Audit-critical events cannot be silently dropped.
- Telemetry event drops must be counted and reported.
- Process crashes, timeouts, malformed JSON, request-id mismatch, digest
  mismatch, and output overflow must not crash the host.
- Quiescent engine state has zero active runs, worker leases, and framework-owned
  shared allocations.
- Runtime and reports cannot read authoring graph data through a bypass path.
- Stateful execution is non-cacheable without deterministic state contracts.
- Report generation continues to use RunSnapshot as its only durable fact source.

## Evidence Rules

Every status change must record the exact command, date, commit, exit code, test
count, and artifact path. A previous run, partial test filter, or generated file
without command evidence does not close a gate.
