# Python Worker Bridge Example

This example records the M09.1 process-isolated Python Worker contract.

The bridge is intentionally not pybind-first. Blueprint Runtime talks to a Python
worker process through the explicit `stdio_pipe` contract: request NDJSON on
stdin, response NDJSON on stdout, and diagnostic logs on stderr. Large physical
arrays should travel as artifact references under `staging_root` or
`allowed_artifact_roots`; inline `payload` is reserved for small JSON control
data.

Files:

- `python_worker_spec.template.json`: launch, protocol, timeout, limits, and cache identity.
- `python_blueprint_workflow.json`: minimal two-node `Python.External` graph shape.

Runtime requirements:

- `protocol_version` must be `openocean.python_worker.v1`.
- `cache_identity` must match `PlanNode::adapter_id` when cache identity enforcement is enabled.
- Workers emit exactly one NDJSON response line with `kind=result` and matching `request_id`.
- `stderr` is diagnostic-log-only and never a successful data output.
- File-backed artifacts must stay under the staging or explicitly allowed roots.
