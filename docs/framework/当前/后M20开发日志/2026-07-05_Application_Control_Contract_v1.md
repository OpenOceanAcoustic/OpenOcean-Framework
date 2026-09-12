# Application Control Contract v1

Status: Implemented, awaiting full regression verification

## Purpose

This slice starts the second completeness goal: Application Control Module.
The immediate target is to stop treating AppHost commands as scattered string
conventions across C++, FastAPI, and Studio. The C++ backend now exposes a
queryable Application Control command catalog through `openocean_app_host`.

## Code Facts

- C++ contract header:
  - `cpp/include/openocean/app/control_contract.hpp`
- C++ contract implementation:
  - `cpp/src/app/control_contract.cpp`
- AppHost command:
  - `list_control_commands`
- FastAPI contract fields:
  - `app_control_contract_version`
  - `app_host_commands`
- Tests:
  - `cpp/tests/unit/app/test_openocean_app_host.cpp`
  - `py/tests/test_fastapi_contract.py`

## Contract Boundary

The command catalog describes the stable control plane between UI/FastAPI and
the C++ backend. It does not create a second execution path. Graph validation,
run execution, pause/cancel/resume, event reads, snapshots, reports, and socket
mutations still go through `OpenOceanEngine` and `Runner`.

## Commands Covered

The v1 catalog covers:

- Host commands: `probe`, `list_control_commands`, `ping`, `shutdown`
- Session commands: `create_session`, `list_sessions`, `close_session`
- Plugin command: `install_plugin`
- Graph commands: `load_installed_sample`, `set_graph_json`,
  `export_graph_json`, `apply_graph_patch`, `list_blueprint_node_templates`,
  `create_value_control_for_socket`, `create_sink_for_socket`, `validate_graph`
- Run commands: `run_blocking`, `start_run`, `resume_run`, `request_pause`,
  `request_cancel`, `build_report`, `events_since`, `run_status`

Each descriptor records category, required fields, purpose, whether it is safe
for scenario/interactive mode, whether it mutates graph state, and whether it
controls a run.

## Acceptance

Required verification:

```powershell
cmake --build --preset gcc-debug --target test_openocean_app_host
ctest --preset gcc-debug -R test_openocean_app_host --output-on-failure
C:\Users\ly\AppData\Local\Programs\Python\Python312\python.exe -m pytest py\tests\test_fastapi_contract.py::test_contract_endpoint_and_openapi_are_ui_ready -q
```

Observed so far:

- C++ AppHost contract test passes.
- FastAPI `/contract` test passes and obtains command facts through AppHost.

## Follow-ups

- Replace remaining ad hoc command literals in `EngineService` with Python-side
  typed command helpers.
- Let Studio read `/contract` before enabling advanced controls.
- Add command-level negative tests for required-field diagnostics.
- Add a later generated-contract step if the Python and TypeScript copies start
  drifting from the C++ catalog.
