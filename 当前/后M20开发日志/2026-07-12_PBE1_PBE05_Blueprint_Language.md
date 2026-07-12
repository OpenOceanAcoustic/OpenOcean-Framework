# PBE-05 Blueprint Language v1

Date: 2026-07-12
Status: Implementing; functional verification passed, coverage and sanitizer certification pending

## Implemented

- BlueprintAsset v2 language contracts and v1 workflow migration.
- Typed entry/return/call/interface/event/state node metadata.
- BlueprintProgramCompiler with dependency, recursion, purity, registry digest,
  interface method and static implementation signature checks.
- ExecutionPlan v3 language program and deterministic program digest.
- Isolated CallFrame runtime with typed input/output publication and depth cap.
- Transactional LanguageStateStore with failure rollback and bounded storage.
- Declared state defaults and per-cell byte budgets enforced by Runtime.
- Nested interface calls rewritten to their static implementations inside compiled callables.
- Pure callable cache keyed by callable/program/input identity.
- PBE-04 scheduled interface-call activation through the same language runtime.
- Simulation checkpoint v2 language state and RunSnapshot v3 language facts.
- Engine, AppHost and FastAPI project-asset language operations.

## Compatibility

- Existing batch BlueprintDocument behavior remains unchanged.
- ExecutionPlan v1/v2, checkpoint v1 and RunSnapshot v1/v2 remain readable.
- M12 subworkflow contracts remain available for compatibility, but new
  project assets compile through BlueprintProgramCompiler.

## Verification Evidence

- `cmake --build --preset gcc-debug`: passed.
- `ctest --preset gcc-debug --output-on-failure`: 96/96 passed.
- Python service tests: 21 passed, 1 skipped.
- `npm --prefix ui run build`: passed; Vite reports a non-blocking bundle-size warning.

## Pending Certification

- LCOV line and branch coverage are intentionally deferred.
- ASAN/UBSAN certification is not claimed by this functional slice.
