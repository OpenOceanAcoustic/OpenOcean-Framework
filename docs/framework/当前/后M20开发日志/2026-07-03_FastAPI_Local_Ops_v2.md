# FastAPI Local Ops v2

Date: 2026-07-03

## Status

Implemented, Python-tested.

## Purpose

This slice makes the FastAPI service operable as a long-running local UI backend. It does not change the Framework execution chain:

```text
FastAPI -> AppHostAdapter -> openocean_app_host.exe -> OpenOceanEngine -> Runner -> RunSnapshot/Report
```

The goal is service health, configuration visibility, local state inspection, safe temporary cleanup, stuck-run reconciliation, and service logs.

## Code Facts

- Added `/ops/*` REST endpoints for local service operations.
- Added rotating service log at `<workspace>/service_state/logs/openocean_service.log`.
- Added app_host invocation audit summaries: command, return code, duration, stdout/stderr byte counts, and truncation flags.
- Added file-backed run listing and stuck-run reconciliation.
- Added cleanup planner/apply flow for service-owned temporary files.
- Added Python tests for ops health, degraded app_host health, run reconciliation, cleanup dry-run/apply, and plugin-store cleanup exclusion.

## Ops API

- `GET /ops/health`
- `GET /ops/config`
- `GET /ops/state`
- `GET /ops/runs?lifecycle=running|completed|failed`
- `POST /ops/runs/reconcile`
- `POST /ops/cleanup/dry-run`
- `POST /ops/cleanup/apply`
- `GET /ops/logs/recent?limit=100`

## Cleanup Boundary

Allowed cleanup targets:

- `service_state/scenarios/*.json`
- `service_state/results/*.result.json`
- completed/failed run record JSON files
- completed/failed run artifact directories

Forbidden cleanup targets:

- `plugin_store`
- `.apkg` packages
- cache directories
- build/bin outputs
- arbitrary user paths
- running runs and running run artifacts

## Boundary

- No plugin store governance in v2.
- No plugin uninstall, registry repair, or package migration.
- No WebSocket, pybind, remote deployment, or multi-user permission model.
- Logs are operational hints only; RunSnapshot and generated report remain the running fact sources.
- Cleanup does not read or delete large payload artifacts outside the service workspace.

## Acceptance

Required:

```text
python -m pytest py/tests -q
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_openocean_app_host|test_openocean_cli|test_openocean_engine" --output-on-failure
ctest --preset gcc-debug --output-on-failure
git diff --check
```

Executed so far:

```text
python -m pytest py/tests -q
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_openocean_app_host|test_openocean_cli|test_openocean_engine" --output-on-failure
ctest --preset gcc-debug --output-on-failure
```

Result:

```text
Python tests: 8/8 passed
C++ targeted tests: 3/3 passed
C++ full tests: 64/64 passed
```

## Follow-ups

- Add interactive pause/cancel through an interactive host or pybind Facade binding before exposing those controls over HTTP.
- Add WebSocket event streaming after the polling event API is stable.
- Add plugin store governance separately under the Plugin Infrastructure branch.
