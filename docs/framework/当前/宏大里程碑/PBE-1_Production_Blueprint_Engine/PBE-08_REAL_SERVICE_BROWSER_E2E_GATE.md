# PBE-08 Real Service Browser E2E Gate

Date: 2026-07-13
Status: Implementing

## Goal

Prove the real product chain without mocked HTTP:

```text
Playwright Browser
-> React Studio
-> FastAPI
-> Interactive AppHost
-> OpenOceanEngine
-> Project / Blueprint / Debug / Trace
-> Runner / RunSnapshot
```

This gate does not add a new Blueprint language, plugin marketplace, domain
physics contract or PBE-09 packaging behavior.

## Isolation Contract

- Every test run owns a unique temporary workspace, plugin store, service
  state, cache, snapshots and reports.
- Services listen only on `127.0.0.1` and use dynamically selected ports.
- The harness must never read, modify or clean a developer's production
  workspace or plugin store.
- Startup, output and shutdown are bounded. A failed test must terminate
  FastAPI, AppHost and child workers and report remaining resources.
- Persistent facts come from project assets, transactions, RunSnapshot and
  `.ootrace`; service logs are diagnostic evidence only.

## Functional Gates

1. Start the real FastAPI service and interactive AppHost and wait for a ready
   health response.
2. Create a project and workflow/function/interface assets through Studio.
3. Open and switch assets without crossing session or document state.
4. Apply revision-aware graph edits and verify journal Undo/Redo after reopen.
5. Run a Core builtin control -> executor -> sink graph and read its Snapshot,
   report and bounded Trace.
6. Start a DebugSession and exercise breakpoint, Watch, Call Stack, Step Into,
   Step Over and Continue through FastAPI only.
7. Load a deterministic 500-node/1000-edge fixture and record usability and
   resource evidence.
8. Verify process, lock, lease, shared-memory and temporary-directory cleanup.

Bellhop is an optional OOB smoke after the Core fixture passes. Bellhop
physical correctness does not block this gate.

## Failure Matrix

- FastAPI or AppHost startup failure.
- Health timeout, broken pipe, malformed JSON and oversized service output.
- Invalid project path and stale asset revision.
- Compiler or executor failure.
- Damaged Trace artifact.
- Browser refresh during an active run.
- Interrupted test cleanup.

Every failure must be structured, leave Studio out of infinite loading, and
permit a following healthy test to run.

## Acceptance

- Existing C++, Python, Vitest and mocked Playwright suites remain green.
- Real-service Playwright covers project, transaction, run, debug and Trace.
- No test-owned process or resource remains after teardown.
- The large-graph fixture has reproducible timing and memory evidence.
- `git diff --check` passes.

PBE-08 remains `Implementing` after this functional gate until line/branch
coverage and configured sanitizer certification are recorded.

## Recorded Evidence

Fresh execution on 2026-07-13:

| Gate | Result |
| --- | --- |
| GCC Debug build | Passed |
| CTest | 100/100 passed |
| Python/FastAPI | 23 passed, 1 skipped |
| Vitest | 17/17 passed |
| Vite production build | Passed; existing bundle-size warning retained |
| Mock Playwright | 4/4 passed |
| Real-service Playwright | 1/1 passed in 8.1 s |
| Real scenario scope | Project/assets, Undo/Redo, run, Snapshot/report/Trace, Debug, 500 nodes/1000 edges |
| Teardown | Isolated workspace removed; no AppHost/worker process remained |
| Formatting | `git diff --check` passed |

The real gate found a runtime completion-boundary race: a worker could publish
ready downstream work and drop the active-worker count between the executor's
empty queue read and its deadlock check. `Scheduler::is_stranded` now checks
unfinished, ready, cancelled and active-worker facts as one guarded predicate.
The Core-chain regression and all product suites pass with this correction.
