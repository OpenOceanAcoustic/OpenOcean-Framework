# FastAPI Interactive Control v3

Date: 2026-07-03

## Status

Implemented, Python-tested, C++ app_host targeted-tested.

## Purpose

This slice upgrades the FastAPI service from batch scenario execution to an interactive local control bridge:

```text
FastAPI -> InteractiveAppHostAdapter -> openocean_app_host interactive NDJSON
        -> OpenOceanEngine -> Runner -> RunSnapshot/Report
```

The goal is to let a future UI start runs, poll status/events while the run is active, request pause/cancel/resume, and still keep RunSnapshot/Report as the audited fact source.

## Code Facts

- `openocean_app_host` now supports `interactive --workspace <dir> --plugin-store <dir>`.
- Interactive protocol is NDJSON over stdio with request `id` matching and structured `ok/status/result` responses.
- FastAPI now defaults to a persistent `InteractiveAppHostAdapter` instead of one-shot scenario subprocesses.
- FastAPI run endpoints now include pause, cancel, and resume controls.
- Graph mutation is rejected while the session has an active run.
- `/ops/health` includes interactive app_host process state.

## Boundary

- No WebSocket in v3; UI should poll `/runs/{id}` and `/runs/{id}/events`.
- No pybind in v3; Python still talks only to `openocean_app_host`.
- No plugin store governance, uninstall, registry repair, or remote service hardening.
- Pause/cancel are cooperative and depend on Runner/executor checkpoint boundaries.
- A service restart does not magically regain control of an active in-memory run; v2 reconcile handles stale running records.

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
ctest --preset gcc-debug -R test_openocean_app_host --output-on-failure
ctest --preset gcc-debug -R "test_openocean_app_host|test_openocean_engine|test_openocean_cli" --output-on-failure
ctest --preset gcc-debug --output-on-failure
```

Result:

```text
Python tests: 10/10 passed
C++ app_host targeted test: passed
C++ targeted tests: 3/3 passed
C++ full tests: 64/64 passed
```

## Follow-ups

- Add WebSocket only after HTTP polling semantics are stable.
- Add a stronger slow-run fixture if future UI tests need deterministic pause success.
- Add pybind or native service binding only if subprocess bridge latency becomes a measured bottleneck.
