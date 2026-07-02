# Application Facade v1

Date: 2026-07-02
Status: Verified; pending commit.

## Purpose

Application Facade v1 turns the current Framework backend into a stable C++ engine surface for future FastAPI, desktop UI, WebSocket, or Python binding layers.

The UI/service layer must call this Facade instead of directly touching `Runner`, `DAGExecutor`, `ProcessPool`, `SharedArtifactStore`, plugin registry internals, or ad-hoc `.apkg` parsing logic.

The product chain remains:

```text
UI/FastAPI glue
  -> openocean::app::OpenOceanEngine
  -> Runner
  -> GraphCompiler
  -> ExecutionPlan
  -> ProtocolWorkerRuntime
  -> ProcessPool / SharedArtifactStore
  -> RunSnapshot
  -> HTML Report
```

## Implemented Code Facts

- Added `openocean::app::OpenOceanEngine`.
- Added `EngineConfig` for workspace, plugin store, cache, snapshot/report, process pool, shared artifact budget, and concurrency limits.
- Added session APIs:
  - `create_session`
  - `close_session`
  - `list_sessions`
- Added graph editing APIs:
  - `set_graph_json`
  - `export_graph_json`
  - `apply_graph_patch`
  - `validate_graph`
- Added plugin APIs:
  - `install_plugin`
  - `list_plugins`
  - `inspect_plugin`
  - `resolve_plugin_runtime`
- Added run APIs:
  - `start_run`
  - `run_blocking`
  - `resume_run`
  - `request_pause`
  - `request_cancel`
  - `run_status`
  - `events_since`
  - `build_report`
- Added reusable runtime resolver:
  - installed `.apkg` registry lookup
  - package inspection
  - process worker stub parsing
  - `ProtocolWorkerRuntimeSpec` construction
  - sample graph/payload loading
  - graph node patching for runtime cache/version facts
- Refactored `openocean_runtime_host` so CLI `probe/run-sample` shares the same resolver logic as Facade.
- Added optional external `RunControl` injection into `RunnerRequest` and `RunContext`.

## Design Boundary

- No FastAPI, HTTP, WebSocket, React, or desktop UI code in this slice.
- No new water-acoustic physical payload contract.
- No in-process C++ plugin ABI is exposed.
- No direct UI access to process pool, shared memory pool, cache internals, or plugin registry internals.
- Event stream is for live observation only; RunSnapshot remains the audit truth.
- Pause/cancel are cooperative. They take effect at node boundaries, control-flow checkpoints, and executor-supported token checks; they do not promise unsafe forced termination of a running algorithm worker.

## Runtime Semantics

Facade maintains UI/backend sessions. A session owns a Blueprint graph draft plus per-node JSON/stable-envelope payload bytes.

Graph edits are rejected while a session has an active run. The intended UI behavior is:

```text
edit graph -> validate -> start/run -> observe events -> inspect status/report
```

For process plugins, Facade resolves installed `.apkg` packages from the configured plugin store and registers `ProtocolWorkerRuntime` executors in the `NodeExecutorRegistry` for each run. Each run creates its own process pool and shared artifact store budget, keeping worker state outside long-lived UI session state.

## Acceptance Performed

Targeted verification:

```text
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_openocean_engine|test_openocean_cli|test_runner_api|test_protocol_worker_runtime|test_process_pool" --output-on-failure
```

Result:

```text
5/5 targeted tests passed
```

Full-suite verification:

```text
cmake --build --preset gcc-debug
ctest --preset gcc-debug --output-on-failure
```

Result:

```text
61/61 tests passed
```

New test:

```text
cpp/tests/unit/app/test_openocean_engine.cpp
```

The test covers:

- session creation, duplicate/invalid id rejection, close semantics
- graph JSON round-trip
- typed graph patch add node/add edge/set payload
- invalid payload rejection
- plugin package installation through Facade
- runtime resolver from installed plugin store
- Bellhop-style `.apkg` packaged with mock process worker
- Facade `run_blocking`
- RunSnapshot and HTML report generation
- event stream retrieval
- defensive missing-session/missing-run errors

## Follow-ups

- Full-suite `ctest --preset gcc-debug --output-on-failure` must pass before final commit.
- FastAPI/Python binding should be the next glue slice, but it must call `OpenOceanEngine`.
- UI event delivery can use polling or WebSocket, but the backend source should be `events_since(run_id, seq)`.
- A future service layer should expose graph patch commands rather than letting the UI mutate backend internals.
