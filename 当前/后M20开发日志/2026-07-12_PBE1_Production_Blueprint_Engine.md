# PBE-1 Production Blueprint Engine

Date: 2026-07-12
Status: PBE-00 Verified; PBE-01 Implementing

## Goal

Open a production-closure umbrella over M00-M20 and evolve the current batch
workflow runtime into a hybrid simulation blueprint engine with structured
trace, reliability gates, project assets, deterministic event scheduling,
language abstractions, debugging, plugin certification, and Studio integration.

## Current Facts

- BlueprintDocument, GraphCompiler, ExecutionPlan, Runner, DAG Runtime, cache,
  RunSnapshot, report, process plugins, Stable ABI, SDK/APKG, AppHost, FastAPI,
  and the socket-oriented Studio prototype already exist.
- The current CTest catalog contains 73 tests; a fresh isolated baseline is
  required before PBE-00 can be closed.
- Dedicated trace sessions, debugger contracts, simulation time domains,
  project asset transactions, and systematic soak gates do not yet exist.

## Boundaries

- PBE-1 is not M21.
- It does not implement acoustic algorithms or unified acoustic payloads.
- It does not adopt Actor/World/rendering/physics/global-Tick semantics.
- It does not add a malicious-plugin sandbox or DLL hot unload.
- Windows is the primary release platform for this milestone.

## Entry Gate

1. Land the umbrella plan, status ledger, and acceptance matrix.
2. Record a fresh build/test/coverage/performance baseline.
3. Close PBE-00 before implementing PBE-01 trace behavior.

## PBE-00 Evidence

- GCC Debug clean build completed; CTest 73/73 passed in 64.90 seconds.
- GCC Coverage CTest 73/73 passed; lines 86.4%, functions 91.3%; branch data is
  currently absent and remains a release-gate infrastructure issue.
- M20 E2E fixture passed 20/20 process runs; median 212.198 ms, p95 249.254 ms.
- Engine fixture passed 5/5 process runs; median 5,470.337 ms, sampled maximum
  working set 108.301 MiB and handle count 120.
- Full evidence: `当前/宏大里程碑/PBE-1_Production_Blueprint_Engine/BASELINE_2026-07-12.md`.

## Next Slice

PBE-01 begins with a trace contract and persistence test. Production code is
added only after the new test is observed failing for the missing behavior.
