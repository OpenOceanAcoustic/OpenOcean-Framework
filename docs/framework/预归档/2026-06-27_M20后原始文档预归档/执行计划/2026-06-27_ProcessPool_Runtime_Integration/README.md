# ProcessPool Runtime Integration Plan

Date: 2026-06-27

Pre-archive note: this is the original scattered execution-plan document. Current post-M20 facts are maintained in `当前/POST_M20_DEVELOPMENT_CHANGELOG.md` and `当前/后M20开发日志/2026-06-27_ProtocolWorkerRuntime_Integration.md`.

## Summary

This slice integrates ProcessPool v1 into a production-shaped runtime path without pooling arbitrary command-line tools. The integration introduces a protocol worker runtime facade for workers that explicitly implement `openocean.process_worker.v1`.

This is an M08/M09 process-runtime infrastructure backfill, not M21 and not an acoustic-domain module.

## Design

The new path is:

```text
Runner
  -> DAG Runtime
  -> registered protocol process worker executor
  -> ProcessPoolManager
  -> openocean.process_worker.v1 NDJSON worker
  -> RunSnapshot / cache / diagnostics
```

The default one-shot command and Python paths remain valid safety fallbacks. Only workers with the explicit protocol contract may use the pool.

## Key Changes

- Add `openocean::process::ProtocolWorkerRuntime`.
- Add `ProtocolWorkerRuntimeSpec` carrying `ProcessWorkerSpec`, `ProcessPoolKey`, input/output pins and pooling mode.
- Add `install_protocol_worker_node_executor` so DAG Runtime can execute protocol workers through the normal `NodeExecutorRegistry`.
- Require cache identity alignment:
  - `PlanNode::adapter_id` must equal the protocol worker effective cache identity.
  - The effective identity includes plugin id/version, ABI, manifest node, executable digest, environment fingerprint, protocol and M19 generation.
- Merge ProcessPool facts into `RunContext` node provenance so RunSnapshot and runtime cache artifacts can audit the worker.
- Keep ordinary `CommandRuntime` and `PythonWorker` one-shot behavior unchanged in this slice.

## Safety Rules

- Pooling is opt-in per worker spec.
- `ProcessPoolManager` is required when pooled mode is enabled.
- One-shot fallback uses the same protocol worker contract but shuts down the temporary pool after the request.
- Bad JSON, request id mismatch, protocol mismatch, timeout, reset failure and health failure remain fatal to the worker.
- No DLL unload and no in-process execution are introduced.

## Test Plan

- Direct unit tests:
  - spec validation rejects mismatched key/spec facts;
  - pooled runtime reuses a healthy worker;
  - one-shot mode runs without a long-lived pool;
  - effective cache identity changes with generation.
- Runtime integration tests:
  - DAG executor runs a protocol worker node through `NodeExecutorRegistry`;
  - output payload is materialized into `RunContext`;
  - RunSnapshot contains pool key, generation, executable digest, reuse and PID facts;
  - cache identity mismatch is rejected with diagnostics.

## Acceptance Commands

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "protocol_worker|process_pool" --output-on-failure
ctest --preset gcc-debug --output-on-failure
git diff --check
```

## Non-goals

- Do not pool arbitrary `CommandRuntime` commands.
- Do not replace Python worker one-shot behavior in this slice.
- Do not introduce a second product execution path outside Runner/DAG Runtime.
- Do not define acoustic physical payloads.
