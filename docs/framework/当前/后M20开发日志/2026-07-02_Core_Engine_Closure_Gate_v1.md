# Core Engine Closure Gate v1

Date: 2026-07-02
Status: Verified; pending commit.

## Purpose

Core Engine Closure Gate v1 hardens the framework execution loop itself:

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> Runner
  -> DAG Runtime
  -> Cache
  -> RunSnapshot
  -> HTML Report
```

This slice is a Core Engine slice only. It does not add FastAPI, HTTP, WebSocket, React UI, `.apkg` validator, plugin market logic, Bellhop-specific behavior, or a unified water-acoustic physical payload contract.

## Implemented Code Facts

- Added a reusable `ExecutionPlan` pre-runtime validator in the compiler layer.
- Runner now validates compiled plans before entering `DAGExecutor`.
- Runtime snapshots now materialize a node record for every plan node, including nodes pending after pause or blocked after failure.
- Added a stable RunSnapshot comparator for golden-style tests; timestamps are ignored by default.
- Added RunSnapshot consistency validation against `ExecutionPlan` and `ExecutionResult`.
- Runner reads back written RunSnapshot files and fails at `SnapshotFailed` if facts are inconsistent.

## Design Boundary

- `GraphCompiler` still owns graph-to-plan compilation.
- `ExecutionPlan` validator owns pre-runtime plan integrity.
- `DAGExecutor` keeps its runtime defensive checks as a final safety net.
- RunSnapshot remains the audit truth; event streams are live observation only.
- Plugin packaging, `.apkg` validation, installer policy, process pool, shared memory pool, SDK, and domain plugins stay in their own main streams.

## Acceptance Performed

Verification performed:

```text
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "runner|execution_plan|snapshot|report|cache|core" --output-on-failure
ctest --preset gcc-debug --output-on-failure
```

Result:

```text
Targeted Core gate: 9/9 tests passed.
Full suite: 64/64 tests passed.
```

Covered:

- Valid Graph -> ExecutionPlan -> Runner -> Snapshot -> Report remains green.
- Invalid plan identities, topology, pin contracts, edge references, and unsafe mapping provenance fail before Runtime.
- Pause snapshots include pending node facts.
- Snapshot comparator detects lifecycle/cache drift while ignoring timestamp noise.
- Snapshot consistency validation catches missing node records and mismatched execution counters.

## Follow-ups

- `.apkg_validator` remains a Plugin Infrastructure follow-up, not Core.
- FastAPI/UI binding remains an Application Control follow-up, and must use Facade/Runner facts rather than calling Core internals directly.
- M20+N acoustic algorithms remain Domain Plugin work and must not force Core to define a unified physical payload.
