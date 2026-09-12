# UI Socket Blueprint v2

Status: Implemented, awaiting full regression verification

Date: 2026-07-04

## Summary

This slice changes the UI direction from "plugin node plus Inspector form" to a real Blueprint socket model.

Each plugin payload field is a socket. A field value may come from:

- an upstream plugin or adapter output;
- a first-class value control node;
- a plugin default, only when the schema allows it.

Plugin outputs are also field sockets and can connect to downstream plugins, adapters, plot previews, or save/export sinks. The UI no longer treats `bellhop_payload` as one opaque form blob.

## Design Boundary

- Core still does not define a unified acoustic physical payload.
- Bellhop fields come from Bellhop plugin schema/editor metadata.
- Fixed values are represented as graph nodes, not hidden UI-only state.
- Runtime truth still flows through `GraphPatch -> GraphCompiler -> Runner -> RunSnapshot/report`.
- v2 does not add WebSocket, pybind, domain-specific Bellhop plotting, plugin market governance, or array-element sockets.

## Implemented Code Facts

- C++ builtin nodes:
  - `Builtin.Value.Number`
  - `Builtin.Value.String`
  - `Builtin.Value.Bool`
  - `Builtin.Value.Enum`
  - `Builtin.Value.Json`
  - `Builtin.Value.Array`
  - `Builtin.Value.FilePath`
  - `Builtin.Sink.SaveJson`
  - `Builtin.Sink.SaveArtifact`
  - `Builtin.Sink.PlotPreview`
- `OpenOceanEngine` now registers builtin executors for sessions and skips plugin-store resolution for `openocean.builtin`.
- `GraphCompiler` preserves edge-level `field_bindings` in relaxed plugin-runtime compile mode.
- React Flow UI now has:
  - socket-first plugin nodes;
  - value control nodes;
  - sink nodes;
  - plus action on input sockets to create a matching control node;
  - save/plot actions on output sockets to create matching sink nodes;
  - Inspector for control/sink configuration and plugin socket status.

## Acceptance

Required verification:

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_builtin_nodes|test_openocean_engine|test_openocean_app_host|test_execution_plan_runtime" --output-on-failure
C:\Users\ly\AppData\Local\Programs\Python\Python312\python.exe -m pytest py/tests -q
npm run build
git diff --check
```

Current targeted facts already established during implementation:

- builtin node tests pass;
- engine can run `Builtin.Value.Number -> Builtin.Sink.SaveJson` through Runner;
- FastAPI can create the same graph via graph patch and run it;
- UI TypeScript and Vite production build pass.

## Follow-Ups

- Add richer UI interaction tests once a browser-level test harness is selected.
- Add domain plugin plot nodes for Bellhop TL/ray/arrival after artifact layout is finalized.
- Add array element sockets only after schema metadata can describe element semantics safely.
- Keep `.apkg_validator` under Plugin Infrastructure, not Core or UI Control Plane.
