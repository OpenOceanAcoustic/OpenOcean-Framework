# UI Control Plane Contract v1

Date: 2026-07-03

## Status

Implemented, Python-tested.

## Purpose

This slice freezes the FastAPI UI-facing contract after FastAPI v1/v2/v3:

```text
Frontend Blueprint Editor
-> FastAPI REST Control Plane
-> InteractiveAppHostAdapter
-> openocean_app_host interactive
-> OpenOceanEngine
-> Runner
-> RunSnapshot / HTML Report
```

It does not add UI, WebSocket, pybind, plugin store governance, or acoustic domain algorithms.

## Code Facts

- Added `/contract` and `/api/contract` as read-only UI contract endpoints.
- FastAPI service version now uses `post-m20-ui-control-plane-v1`.
- OpenAPI schema now includes examples/descriptions for core UI DTOs.
- Request validation errors are normalized into `{ok:false,status:{code,message,field_path,suggestion}}`.
- Added FastAPI-only UI-ready E2E gate for install/session/sample/patch/validate/run/events/snapshot/report.

## UI Contract Boundary

- Frontend submits graph JSON, graph patch operations, node payload JSON, and edge field bindings.
- Mapping, adapter, and payload semantics are represented through graph/patch/plugin schema, not direct backend internals.
- Frontend must not call Runner, DAG Runtime, ProcessPool, SharedArtifactStore, plugin worker internals, or cache internals.
- Runtime observation uses HTTP polling:

```text
GET /runs/{run_id}
GET /runs/{run_id}/events?sequence=N
```

- Run facts remain RunSnapshot and HTML report generated from RunSnapshot.

## Acceptance

Required:

```text
python -m pytest py/tests -q
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_openocean_app_host|test_openocean_engine|test_openocean_cli" --output-on-failure
ctest --preset gcc-debug --output-on-failure
git diff --check
```

Executed so far:

```text
python -m pytest py/tests -q
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_openocean_app_host|test_openocean_engine|test_openocean_cli" --output-on-failure
ctest --preset gcc-debug --output-on-failure
```

Result:

```text
Python tests: 13/13 passed
C++ targeted tests: 3/3 passed
C++ full tests: 64/64 passed
```

## Follow-ups

- Build minimal frontend prototype only after this contract stays stable.
- Add WebSocket later only if HTTP polling becomes insufficient.
- Add dedicated frontend schema export if generated OpenAPI alone is not ergonomic enough.
