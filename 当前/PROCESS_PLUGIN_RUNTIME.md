# Process Plugin Runtime

Date: 2026-06-27

OpenOcean treats process-level plugins as the preferred safety boundary for untrusted or experimental external code. Process isolation is stricter and easier to audit than in-process DLL or embedded interpreter execution.

## Existing Runtime Boundaries

| Slice | Code facts | Current role |
| --- | --- | --- |
| M08 Command Runtime | `command/command_runtime.hpp` | Runs external executables through explicit command specs, staging, limits, exit code handling and timeout. |
| M09 Python Worker | `python/python_worker.hpp` | Communicates with Python through process pipes and NDJSON-style control/data contracts. |
| Process Pool v1 | `process/process_pool.hpp` | Local persistent worker infrastructure, not yet wired into production CommandRuntime/PythonWorker paths. |

Python is not embedded into the core process as the default runtime. One-shot process execution remains the safest fallback.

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

Future integration into CommandRuntime, PythonWorker or SDK-installed plugins must be opt-in, generation-aware, and covered by M20 E2E before becoming a product runtime path.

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
