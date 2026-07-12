# PBE-02 Reliability Gate

Date: 2026-07-12
Status: Implementation verified; certification pending
Depends on: PBE-01 `.ootrace`

## Goal

Prove that worker crashes, hangs, malformed protocol messages, exhausted
budgets, cancellation, and repeated runs leave the engine in a measurable
quiescent state. PBE-02 does not change plugin physical semantics or add a
second resource owner.

## Resource Ownership Decision

Existing owners remain authoritative:

- `ResourceManager`: managed temporary directories only;
- `ThreadPool`: queued and active tasks;
- `ProcessPoolManager`: workers, leases, timeouts, protocol failures;
- `SharedArtifactStore`: allocations, committed allocations, bytes;
- `OpenOceanEngine`: active runs and run control.

PBE-02 adds a read-only `ResourceLedger` that samples these owners. It does not
release resources on their behalf. Quiescence failure is a diagnostic and test
failure; cleanup remains the responsibility of the owning subsystem.

## Slices

1. Resource ledger foundation:
   - bounded timestamped samples;
   - current and peak facts;
   - dropped-sample count;
   - strict quiescence verification;
   - stable JSON evidence for soak reports.
2. Engine integration:
   - expose active run, process, shared artifact and temporary directory facts;
   - record run-start, run-end and engine-shutdown samples;
   - add trace events for resource anomalies.
3. Fault injection matrix:
   - worker crash, timeout, malformed JSON, request-id mismatch;
   - output overflow, digest mismatch, allocation exhaustion;
   - thread-pool rejection and cancellation races.
4. Stress and soak runner:
   - deterministic seed and scenario manifest;
   - four concurrent runs, up to eight workers, 512 MiB budget;
   - short CI smoke, one-hour nightly, eight-hour release profiles;
   - final zero-active-resource assertion.

## Acceptance

- No failure may crash OpenOceanEngine or contaminate the next run.
- Every test ends with zero active runs, process workers/leases, shared
  allocations, queued/active thread tasks, and owned temporary directories.
- Repeated shutdown is idempotent.
- Soak evidence includes exact seed, duration, iteration counts, failure matrix,
  peak resources, final resources, trace digest, and build commit.
- PBE-02 code reaches at least 95% line coverage; branch collection remains an
  explicitly tracked release-infrastructure gate.
- One-hour and eight-hour profiles are not represented as complete until their
  wall-clock runs actually finish.

## Implemented Facts

Code commits:

- `6e0dca9`: bounded `ResourceLedger` foundation;
- `4bf4193`: exact process lease accounting, Engine `RunResourceBundle`,
  Runner infrastructure injection, Snapshot/AppHost/FastAPI resource status;
- `2b9374c`: bounded failure artifact materialization and mandatory cleanup;
- `a052b4a`: crash/protocol/output/shared-artifact fault isolation matrix;
- `2cd2840`: auditable smoke/nightly/release runner and Windows pipe shutdown fix;
- `3fe276c`: deterministic filesystem failure tests and coverage closure.

Public operational facts now include:

- `OpenOceanEngine::resource_status()`;
- AppHost `resource_status`;
- FastAPI `GET /ops/resources`;
- RunSnapshot final/peak resource attributes;
- `<snapshot_root>/<run_id>.failure_artifacts/manifest.json` for failed runs;
- `openocean_reliability_runner` with fixed `smoke`, `nightly`, and `release`
  profiles. A short duration is accepted only with `--test-override` and can
  never produce `certified=true`.

## Verification Evidence

Date: 2026-07-12

- GCC Debug: `78/78` CTest passed.
- Python service: `20 passed, 1 skipped`.
- Studio UI: production TypeScript/Vite build passed; the existing large-chunk
  warning remains non-blocking for this Core reliability phase.
- GCC Coverage: `78/78` instrumented tests passed; whole `openocean_core` line
  coverage is `86.5% (20190/23328)`, function coverage is `91.2%`.
- New PBE-02 Core sources:
  - `resource_ledger.cpp`: `95.8% (113/118)`, functions `100%`;
  - `failure_artifact_materializer.cpp`: `96.69% (146/151)` after documented
    LCOV exclusions for nondeterministic mid-operation OS failures;
  - combined new Core source line coverage: `96.28% (259/269)`.
- Branch collection remains unavailable in the current LCOV aggregate and is
  still a PBE-09 infrastructure blocker.

Certified smoke report:

```text
commit: 3fe276c0e2f0b2ee105bfc7c956d4383c89e7b17
profile: smoke
seed: 20260712
duration: 62065 ms
iterations: 571
faults: 2284 injected / 2284 expected / 0 unexpected
peak: 4 active runs, 8 active workers, 7 active leases
final: all tracked resource counters zero
trace digest: b160cd196889b81a411a0aa6511fd958b0980f0681219e6b51a44144af6937c3
snapshot digest: 953ab0e9dfe86edf8b8f3147413d9fc5dc83a6e90f12b0b9bd640ae74b3899cb
```

Generated smoke artifacts remain under `build/gcc-debug/reliability/` and are
not committed.

## Remaining Certification Gates

PBE-02 is not phase-closed yet:

- run the `nightly` profile for a real uninterrupted hour;
- run the `release` profile for a real uninterrupted eight hours;
- replace the obsolete MSYS2 `gcc-asan/gcc-ubsan` presets with an actually
  runnable Visual Studio `clang-cl` ASAN lane and WSL GCC UBSAN lane;
- add a deterministic injected-filesystem backend if mid-copy, mid-enumeration,
  and atomic-manifest-publish failure branches must be tested rather than
  explicitly excluded from line coverage.
