# Process Plugin Runtime

OpenOcean treats process-level plugins as the preferred safety boundary for untrusted or experimental external code.

## Existing Runtime Boundaries

- M08 Command Runtime runs external executables through explicit command specs, staging, stdout/stderr limits, exit code handling, timeout, cache and RunSnapshot facts.
- M09 Python Worker communicates by process pipes and NDJSON control/data contracts. Python is not embedded into the core process as the default runtime.
- Process Pool v1 adds local persistent worker infrastructure but is not yet wired into CommandRuntime or PythonWorker production paths.

## Process Pool v1

```text
future process executor
  -> ProcessPoolManager
  -> WorkerLease
  -> PersistentProcessWorker
  -> openocean.process_worker.v1 NDJSON stdio
```

Pool keys include plugin version, ABI version, manifest node id, executable identity, cache identity, protocol version, environment fingerprint, and M19 generation.

Timeout, request id mismatch, bad JSON, output overflow, reset failure, or health failure destroys the worker and prevents reuse.

## Integration Rule

A one-shot process path remains the safest fallback. Future pool integration must be opt-in, generation-aware, tested with negative cases, and covered by M20 E2E before becoming a product runtime path.
