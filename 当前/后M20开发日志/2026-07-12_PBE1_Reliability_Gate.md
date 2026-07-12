# PBE-02 Reliability Gate

Date: 2026-07-12
Status: Implementing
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
