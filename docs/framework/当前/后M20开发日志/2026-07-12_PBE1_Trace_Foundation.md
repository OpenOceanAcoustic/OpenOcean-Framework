# PBE-01 Trace Foundation

Date: 2026-07-12
Status: Verified for phase scope; sanitizer toolchain gate remains open
Code baseline: `e5acf33`

## Purpose

PBE-01 adds bounded, versioned diagnostic trace without changing the durable
audit role of RunSnapshot. Trace observes Runner and Runtime execution; it does
not become a second execution path or a replacement for Snapshot.

## Implemented Contract

- Added `trace::TraceRecorder`, `TraceSessionConfig`, `TraceEvent`,
  `TraceSummary`, and `TraceArtifact`.
- Added versioned `.ootrace` binary persistence with magic, format version,
  bounded length-prefixed records, body digest, atomic commit, and defensive
  reader limits.
- Added runtime, node, cache, control, scheduler, process, artifact, and
  diagnostic channels. Runner produces runtime/node/cache/control events;
  scheduler and process-worker lifecycle events are integrated explicitly.
- Telemetry overflow is counted and may be dropped. Audit-critical overflow is
  a structured failure and can never be silently accepted.
- Runner, OpenOceanEngine, and AppHost expose trace configuration and summary.
- RunSnapshot records trace path, digest, event counts, telemetry drops, and
  critical-event rejection counts.
- Debug, Coverage, ASAN, and UBSAN presets now use isolated product output
  roots. Release continues to assemble the user-facing root `bin` directory.
- Added `coverage_reset` to delete stale `.gcda` files after recompilation and
  before a coverage test run.

## Defensive Evidence

Tests cover:

- round-trip and idempotent finalization;
- channel filtering and separate telemetry/audit-critical budgets;
- concurrent sequence assignment;
- invalid strings, empty required names, NUL, attribute limits;
- truncated/corrupt magic, version, header, digest, body and trailing bytes;
- invalid JSON, invalid event shape, unknown channel/importance, bad sequence,
  and summary count mismatch;
- missing/unwritable paths and post-finish writes;
- Runner -> Runtime -> Snapshot -> trace artifact linkage;
- process-worker requested/completed events and scheduler-ready events.

## Verification Evidence

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug --output-on-failure
C:\Users\ly\AppData\Local\Programs\Python\Python312\python.exe -m pytest py/tests -q
npm --prefix ui run build
cmake --build --preset gcc-coverage --target coverage_reset
ctest --test-dir build/gcc-coverage --output-on-failure
cmake --build --preset gcc-coverage --target coverage
git diff --check
```

Results:

- C++ Debug: 75/75 passed, 55.58 seconds.
- Python: 19 passed, 1 skipped.
- UI: TypeScript and Vite production build passed; existing large-chunk warning
  remains non-fatal.
- C++ Coverage: 75/75 passed.
- Core overall: 86.4% lines (19,706 / 22,796), 91.3% functions.
- `trace_recorder.cpp`: 95.68% lines (332 / 347), 100% functions.
- Coverage HTML: `build/gcc-coverage/coverage_report/index.html`; generated
  report remains untracked.

## Performance Evidence

The fixed Runner benchmark uses the same graph, cache, snapshot and 200 ms node
workload in both modes. Only standard trace is toggled. Each mode ran 30 times
after three warm-up pairs:

- trace disabled median: 246.138 ms;
- standard trace median: 250.971 ms;
- delta: 4.833 ms, 1.963%;
- disabled p95: 260.961 ms;
- standard trace p95: 267.244 ms.

The exact PBE-00 M20 no-trace fixture was also repeated 20 times: median
92.617 ms versus the recorded 212.198 ms baseline. This is evidence of no
disabled-path regression, not a product throughput claim.

## Open Gates

- LCOV still reports no branch data even though direct GCC `gcov` reports trace
  branch execution. Branch collection and the final 90% branch gate remain
  PBE-09 work.
- `gcc-asan` fails to link because the installed MSYS2 UCRT GCC package has no
  `libasan`; `gcc-ubsan` similarly has no `libubsan`. No sanitizer test was
  represented as passing. A supported Clang/MSVC sanitizer lane or compatible
  runtime package must be established before release certification.
- Artifact-channel automatic lifecycle coverage remains part of PBE-02 data
  plane fault instrumentation; PBE-01 provides and validates the channel and
  custom event API.

## Next Phase

PBE-02 Reliability Gate adds a resource ledger, fault injection, process/data
plane cleanup assertions, concurrency stress, and one-hour/eight-hour soak
entrypoints using `.ootrace` as diagnostic evidence.
