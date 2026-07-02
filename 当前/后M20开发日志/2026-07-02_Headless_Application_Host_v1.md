# Headless Application Host v1

Date: 2026-07-02
Status: Verified; pending commit.

## Purpose

Headless Application Host v1 adds a local C++ control surface before FastAPI/UI work. It executes scenario JSON through `openocean::app::OpenOceanEngine`, proving that dynamic UI-like actions can be handled by the Framework backend without adding HTTP, WebSocket, Python binding, or React dependencies.

The intended chain remains:

```text
scenario JSON
  -> openocean_app_host
  -> OpenOceanEngine
  -> Runner
  -> process plugin
  -> RunSnapshot / HTML report
```

## Implemented Code Facts

- Added `openocean_app_host`.
- Added `probe --workspace <dir> --plugin-store <dir>`.
- Added `scenario <scenario.json> --workspace <dir> [--plugin-store <dir>] --out <result.json>`.
- Added `OpenOceanEngine::load_installed_sample` so the host does not parse installed `.apkg` internals directly.
- Scenario v1 commands:
  - `create_session`
  - `install_plugin`
  - `load_installed_sample`
  - `set_graph_json`
  - `apply_graph_patch`
  - `validate_graph`
  - `run_blocking`
  - `build_report`
  - `events_since`
  - `run_status`
  - `close_session`

## Design Boundary

- No FastAPI, HTTP, WebSocket, Python binding, React, or desktop UI.
- No new water-acoustic physical payload contract.
- Host does not directly call `Runner`, `DAGExecutor`, `ProcessPool`, or `SharedArtifactStore`.
- Host output reports summaries and paths, not large payload bodies.
- Event stream is live observation only; RunSnapshot remains the audit truth.

## Acceptance Performed

Targeted verification:

```text
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_openocean_app_host|test_openocean_engine|test_openocean_cli|test_runner_api|test_protocol_worker_runtime|test_process_pool" --output-on-failure
```

Result:

```text
6/6 targeted tests passed
```

Full-suite verification:

```text
ctest --preset gcc-debug --output-on-failure
```

Result:

```text
62/62 tests passed
```

New test:

```text
cpp/tests/unit/app/test_openocean_app_host.cpp
```

The test covers:

- missing/invalid host command behavior
- `probe` over empty and installed plugin stores
- scenario-driven plugin install
- installed sample graph/payload loading through Facade
- validate/run/report/events/status/close commands
- structured failure for unknown command, corrupt scenario JSON, and invalid output path

## Follow-ups

- Full-suite `ctest --preset gcc-debug --output-on-failure` must pass before final commit.
- FastAPI can later map HTTP/WS operations to these command semantics, but must still call Facade-level APIs.
- Long-running interactive `start_run/pause/cancel/resume` remains a later service-binding concern; v1 keeps the host deterministic and file-driven.
