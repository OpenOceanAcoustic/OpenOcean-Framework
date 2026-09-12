# Process Plugin Runtime

Date: 2026-06-27

OpenOcean treats process-level plugins as the preferred safety boundary for untrusted or experimental external code. Process isolation is stricter and easier to audit than in-process DLL or embedded interpreter execution.

## Existing Runtime Boundaries

| Slice | Code facts | Current role |
| --- | --- | --- |
| M08 Command Runtime | `command/command_runtime.hpp` | Runs external executables through explicit command specs, staging, limits, exit code handling and timeout. |
| M09 Python Worker | `python/python_worker.hpp` | Communicates with Python through process pipes and NDJSON-style control/data contracts. |
| Process Pool v1 | `process/process_pool.hpp` | Local persistent worker infrastructure. |
| Protocol Worker Runtime | `process/protocol_worker_runtime.hpp` | Production-shaped runtime facade for workers that explicitly implement `openocean.process_worker.v1`. |

Python is not embedded into the core process as the default runtime. One-shot process execution remains the safest fallback. Ordinary command tools and current Python workers remain one-shot unless a future slice explicitly adapts them to the protocol worker facade.

## Process Pool v1 Code Facts

Main header:

```text
cpp/include/openocean/process/process_pool.hpp
```

Main implementation:

```text
cpp/src/process/process_pool.cpp
```

Test helper:

```text
cpp/tests/helpers/process_pool_mock_worker.cpp
```

Test:

```text
cpp/tests/unit/process/test_process_pool.cpp
```

Core public types:

| Type | Purpose |
| --- | --- |
| `process::ProcessWorkerSpec` | Executable, arguments, environment, root, protocol and IO/timeout limits. |
| `process::ProcessPoolKey` | Reuse identity: plugin/version/ABI/node/executable/protocol/environment/generation. |
| `process::ProcessPoolPolicy` | Max workers, lease timeout, idle TTL, max requests, reset policy. |
| `process::ProcessPoolManager` | Owns pools and leases. |
| `process::WorkerLease` | RAII worker lease; returns or destroys worker on release. |
| `process::ProcessRunRequest` | One request to a worker. |
| `process::ProcessRunResult` | Result, worker id, process id, reuse/destroy facts. |
| `process::ProcessPoolStats` | Audit counters. |
| `process::ProtocolWorkerRuntimeSpec` | Runtime spec tying a worker spec to a pool key, pins and pooling mode. |
| `process::ProtocolWorkerRuntime` | Executes protocol worker requests through pooled or one-shot mode. |
| `process::ProtocolWorkerRuntimeOptions` | NodeExecutor installation options. |

## Protocol Worker Runtime

The protocol worker runtime is the first production-shaped ProcessPool integration point:

```text
DAGExecutor
  -> NodeExecutorRegistry
  -> ProtocolWorkerRuntime
  -> ProcessPoolManager
  -> openocean.process_worker.v1 worker
```

Cache identity is explicit. `PlanNode::adapter_id` must equal `protocol_worker_effective_cache_identity(key)`, which includes plugin id/version, ABI, manifest node, cache identity, executable digest, protocol, environment fingerprint and generation. This keeps runtime cache keys sensitive to worker version, executable and generation changes.

RunSnapshot node attributes include pool key, generation, worker id, process id, reuse flag, executable digest and environment fingerprint.

## Protocol

v1 worker protocol:

```text
openocean.process_worker.v1
```

Transport:

```text
NDJSON over stdio
```

Expected operations:

```text
init
run
reset
health
shutdown
```

One worker processes one request at a time. Concurrency is achieved with multiple workers under the same pool key.

## Safety Rules

- Worker timeout must kill the process.
- Request id must match.
- stdout, stderr and message size are bounded.
- reset/health failure destroys the worker.
- bad JSON or protocol mismatch destroys the worker.
- lease wait timeout returns structured error.
- worker working directory must remain under pool root.
- pool key must include generation and executable identity.
- no dangerous DLL unload or running executable replacement.

## Integration Rule

Future integration into CommandRuntime, PythonWorker or SDK-installed plugins must be opt-in, generation-aware, and covered by M20 E2E before becoming a product runtime path. The current allowed pooled path is the protocol worker facade; arbitrary CLI commands are not pooled.

The allowed future path is:

```text
Runner
  -> Runtime executor
  -> Command/Python process executor
  -> optional ProcessPoolManager
  -> RunSnapshot/cache/version facts
```

The disallowed path is:

```text
CLI/UI/SDK -> ProcessPoolManager directly -> ad-hoc report
```

## Acceptance

Process runtime changes must verify:

- acquire starts a worker and can reuse it;
- max worker lease timeout fails cleanly;
- run timeout kills worker and prevents reuse;
- bad JSON, request id mismatch, output overflow, reset failure and health failure destroy worker;
- shutdown cleans workers and temp roots;
- snapshot/cache attributes include enough facts to audit pooled execution;
- production integration still goes through Runner.
- `test_protocol_worker_runtime` passes together with `test_process_pool`.
