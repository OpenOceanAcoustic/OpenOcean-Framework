# Backend Socket Contract Gate v1

Date: 2026-07-05

Status: Verified.

## Purpose

This slice moves UI Socket Blueprint v2 from a frontend convention into a backend-owned contract.

The canonical chain is:

```text
ValueControl / Adapter / Upstream Plugin
-> Plugin input field socket
-> Plugin process node
-> Plugin output field socket
-> Sink / Adapter / Downstream Plugin
-> RunSnapshot / Report
```

The frontend should not hand-craft low-level graph patches for common socket operations. It should ask the backend for node templates and use high-level socket mutation APIs.

## Code Facts

- C++ Facade now exposes backend socket models:
  - `BlueprintSocketDescriptor`
  - `BlueprintNodeTemplate`
  - `SocketDirection`
  - `SocketValueKind`
  - `SocketSinkKind`
- `OpenOceanEngine` now exposes:
  - `list_blueprint_node_templates()`
  - `create_value_control_for_socket(...)`
  - `create_sink_for_socket(...)`
- `openocean_app_host` scenario and interactive modes now expose:
  - `list_blueprint_node_templates`
  - `create_value_control_for_socket`
  - `create_sink_for_socket`
- FastAPI now exposes:
  - `GET /blueprint/node-templates`
  - `POST /sessions/{session_id}/graph/socket-control`
  - `POST /sessions/{session_id}/graph/socket-sink`

## Contract Rules

- Plugin field sockets come from installed plugin schema/editor metadata.
- Builtin value controls and sinks are first-class backend templates.
- Socket id remains `<pin_id>::<field_path>`.
- Arrays are v1 whole-field sockets, not element-level sockets.
- Fixed values are represented by `Builtin.Value.*` nodes.
- Output persistence/preview is represented by `Builtin.Sink.*` nodes.
- Connections are ordinary graph edges with `edge.field_bindings`.
- The runtime path remains `OpenOceanEngine -> Runner -> RunSnapshot/Report`.

## Validation Boundary

The backend validates:

- target/source node and pin existence;
- source/target field declaration in the backend template catalog;
- duplicate target field connections;
- required input socket presence through binding, payload, or schema default;
- control kind compatibility with target field type;
- sink kind compatibility with source field;
- safe relative sink paths under run artifact root.

The backend does not:

- define a unified water-acoustic physical payload;
- implement Bellhop-specific plotting;
- expand array element sockets;
- add unit conversion, slice, reshape, merge, or split mapping operations;
- bypass Runner, ProcessPool, SharedArtifactStore, or RunSnapshot.

## Acceptance

Executed verification:

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "builtin_nodes|openocean_engine|openocean_app_host|graph_compiler|execution_plan_runtime" --output-on-failure
ctest --preset gcc-debug --output-on-failure
C:\Users\ly\AppData\Local\Programs\Python\Python312\python.exe -m pytest py/tests -q
npm run build
git diff --check
```

Targeted checks already added:

- C++ Engine template catalog and socket mutation tests.
- AppHost scenario tests for node templates, value controls, and sinks.
- FastAPI contract/OpenAPI tests for node templates and graph mutation DTOs.
- FastAPI-only Bellhop sample flow using backend-created control/sink nodes.

## Follow-Ups

- UI should replace manual graph patch construction with the new socket endpoints.
- Domain plugins may later add specialized plot/sink nodes for Bellhop TL/ray/arrival artifacts.
- `.apkg_validator` remains a Plugin Infrastructure branch item, not part of this Core/Application socket gate.
