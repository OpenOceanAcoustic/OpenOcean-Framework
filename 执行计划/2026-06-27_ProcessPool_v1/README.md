# Process Pool v1 Infrastructure Backfill Plan

Date: 2026-06-27

## Summary

Process Pool v1 is a post-M20 infrastructure backfill for M08/M09 process-based
plugin execution. It is not M21 and not an acoustic algorithm module.

The purpose is to preserve the safety boundary of process-level plugins while
avoiding cold-start cost for Python, MATLAB, AI, and external model workers.

```text
Runner / future process executor
  -> ProcessPoolManager
  -> WorkerLease
  -> PersistentProcessWorker
  -> NDJSON stdio protocol
```

This slice only implements the local process-pool infrastructure and a focused
unit test gate. It does not yet route PythonWorker or CommandRuntime through the
pool.

## Design Rules

- One-shot process execution remains the safest fallback.
- Pooling is opt-in through explicit worker protocol support.
- Workers are keyed by plugin version, ABI, manifest node, cache identity,
  protocol, environment fingerprint, executable identity, and generation.
- Hot reload generation is part of the pool key; new generations must not reuse
  old workers.
- A worker handles only one request at a time in v1.
- Timeout, protocol mismatch, bad JSON, output overflow, reset failure, or
  health failure kills the worker and prevents it from returning to the pool.
- Worker directories must stay under the pool root.
- The pool does not load DLLs and does not replace running executables.

## v1 Implementation

- Add `openocean::process` with `ProcessWorkerSpec`, `ProcessPoolKey`,
  `ProcessPoolPolicy`, `ProcessPoolManager`, `WorkerLease`, and
  `PersistentProcessWorker`.
- Use `openocean.process_worker.v1` over NDJSON/stdin/stdout.
- Support `init`, `run`, `reset`, `health`, and `shutdown`.
- Add a C++ mock worker executable for deterministic tests.
- Add focused `test_process_pool` coverage for lifecycle, reuse, backpressure,
  timeout kill, protocol failure, output limit, and cleanup.

## Acceptance

- `cmake --build --preset gcc-debug`
- `ctest --preset gcc-debug -R test_process_pool --output-on-failure`
- `git diff --check`

No lcov/genhtml is required for this slice. Completion must report feature
coverage for the declared Process Pool v1 matrix, not whole-project line
coverage.

