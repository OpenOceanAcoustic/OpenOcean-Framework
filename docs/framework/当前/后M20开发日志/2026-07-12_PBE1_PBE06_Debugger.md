# PBE-06 Blueprint Debugger v1

Date: 2026-07-12
Status: Implementing; functional verification passed, certification pending

## Implemented

- Run-scoped DebugSession contracts, budgets and blocking controller state machine.
- Before/after node and event breakpoints with re-hit suppression.
- Continue, Step Into, Step Over and Step Event.
- Isolated Blueprint CallFrame stack during nested callable execution.
- Bounded node/callable/state watches with digest and truncation facts.
- `debug` Trace channel and RunSnapshot/provenance audit facts.
- OpenOceanEngine, AppHost interactive and FastAPI debug controls.

## Safety

- Debug configuration does not enter BlueprintDocument or cache identity.
- Process/Python/Command workers are observable only before and after calls.
- Watch evaluation never invokes plugin code or arbitrary expressions.
- Debug timeout cancels a paused run rather than retaining resources forever.

## Verification Evidence

- GCC Debug build passed.
- Full CTest: 98/98 passed.
- Python service tests: 21 passed, 1 skipped.
- TypeScript and Vite production build passed; the existing bundle-size warning remains non-blocking.
- PBE-06 `src/debug/*` line coverage: 95.5% (190/199).

## Pending Certification

- LCOV branch collection reports `no data found`; the 90% branch gate cannot be certified.
- Windows GCC ASAN and UBSAN cannot link because this MSYS2 toolchain lacks
  `libasan` and `libubsan`. Use the planned clang-cl ASAN and WSL GCC UBSAN lanes.
