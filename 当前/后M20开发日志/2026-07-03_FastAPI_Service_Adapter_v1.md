# FastAPI Service Adapter v1

Date: 2026-07-03

## Status

Verified.

## Purpose

This slice adds a local FastAPI service adapter for future UI work. It is a glue layer over `openocean_app_host.exe`, not a second Framework runtime.

```text
FastAPI -> AppHostAdapter -> openocean_app_host.exe -> OpenOceanEngine -> Runner -> RunSnapshot/Report
```

## Code Facts

- New Python service package under `py/openocean_service/`.
- New REST endpoints cover health, plugins, sessions, graph set/get/patch, sample load, validate, run, events, snapshot, and report.
- Python state is file-backed under `<workspace>/service_state/`.
- Runs execute in a background thread and persist result/snapshot/report paths.
- `openocean_app_host scenario` now supports `export_graph_json` so Python does not reimplement graph patch semantics.

## Boundary

- No pybind11 in v1.
- No WebSocket in v1.
- No direct Python calls to Runner, DAG Runtime, ProcessPool, SharedArtifactStore, or plugin worker internals.
- RunSnapshot and generated report remain the fact sources.
- v1 does not promise true running-time pause/cancel.

## Acceptance

Required:

```text
python -m pytest py/tests
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_openocean_app_host|test_openocean_cli|test_openocean_engine" --output-on-failure
git diff --check
```

Executed:

```text
python -m pytest py/tests -q
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_openocean_app_host|test_openocean_cli|test_openocean_engine" --output-on-failure
git diff --check
```

Result:

```text
Python tests: 4/4 passed
C++ targeted tests: 3/3 passed
```

## Follow-ups

- Add an interactive host or pybind Facade binding before claiming true pause/cancel from HTTP.
- Add WebSocket event streaming after event semantics stabilize.
- Add UI-facing schema documentation once frontend work begins.
