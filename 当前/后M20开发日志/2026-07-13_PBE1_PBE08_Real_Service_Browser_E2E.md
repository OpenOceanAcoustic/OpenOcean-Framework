# PBE-08 Real Service Browser E2E Implementation Log

Date: 2026-07-13
Status: Implementing

## Baseline

- CTest: 100/100 passed.
- Python/FastAPI: 23 passed, 1 skipped.
- Vitest: 17/17 passed.
- Mocked-control-plane Playwright: 4/4 passed.
- Real browser-to-FastAPI-to-AppHost execution is functionally certified by this slice.

## Delivery Ledger

| Slice | Status | Evidence |
| --- | --- | --- |
| Isolated service harness | Verified | Dynamic localhost ports, bounded output, isolated `build/pbe08-real-e2e`, process-tree teardown and successful workspace removal |
| Project and transaction browser flow | Verified | Real Studio created workflow/function/interface assets, switched independent sessions and completed journal Undo/Redo |
| Runtime, Debug and Trace flow | Verified | Builtin control -> SaveJson completed; Snapshot/report/Trace read; breakpoint, Watch, Call Stack, Step Over and Continue completed through FastAPI |
| 500-node/1000-edge gate | Verified | One atomic project patch rendered 500 React Flow nodes and 1000 edges without horizontal document overflow |
| Coverage and sanitizer certification | Pending | PBE-08 remains Implementing |

## Rules

- The Core builtin fixture is the mandatory gate; Bellhop is optional smoke.
- No endpoint may bypass FastAPI, AppHost, OpenOceanEngine or Runner.
- Test logs cannot replace RunSnapshot, project journal or Trace facts.
- Test-owned resources must be removed even when setup or assertions fail.

## Fresh Evidence

Executed on 2026-07-13:

- GCC Debug build and CTest: `100/100` passed.
- Python/FastAPI: `23 passed, 1 skipped`.
- Vitest: `17/17` passed; Vite production build passed.
- Mock control-plane Playwright: `4/4` passed.
- Real service Playwright: `1/1` passed in 8.1 s; the product scenario itself completed in 7.4 s.
- `git diff --check` passed with line-ending conversion warnings only.
- Test workspace did not remain and no AppHost/worker process remained after teardown.

The real chain exposed and closed three product defects: empty Blueprint assets
were rendered as a synthetic invalid node, asset-tab activation canceled its
own document request, and debug Watch used a hard-coded pin instead of the
selected socket contract. It also exposed a DAG completion-boundary race where
ready sink work could be misclassified as stranded; the scheduler now checks
pending, ready, cancelled and active-worker state atomically before emitting
`OO-RUNTIME-SCHEDULER-001`.

## Remaining Work

- Per-asset viewport persistence and restore.
- Function/interface language-contract editing and recovery UX.
- Trace timeline pan/zoom virtualization under large trace artifacts.
- PBE-08 line/branch coverage and sanitizer certification.
