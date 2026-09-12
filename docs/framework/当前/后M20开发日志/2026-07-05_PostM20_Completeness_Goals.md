# Post-M20 Completeness Goals

Date: 2026-07-05

Status: Active.

## Purpose

This file turns the 2026-07-05 architecture review into six durable
post-M20 development goals. These goals do not reopen M00-M20 milestone
scope. They deepen the existing framework modules so the current product chain
becomes easier to validate, extend, and operate:

```text
SDK/interface_bind
  -> .apkg
  -> installer / plugin store
  -> Blueprint Graph / socket controls
  -> OpenOceanEngine / AppHost / FastAPI / Studio
  -> Runner
  -> process runtime / data plane
  -> Cache
  -> RunSnapshot
  -> HTML report
```

## Goal 1: Application Control Module

Primary stream: Application Control.

Target:

- Deepen the Application Control Module around a single typed command
  Interface.
- Keep `OpenOceanEngine` as the backend truth source.
- Make `openocean_app_host`, FastAPI, Studio, and future UI bindings adapters
  over the same command Interface.

Current friction:

- Command names, DTO shape, graph patch rules, plugin-node construction, and
  lifecycle rules are repeated across C++, Python, and UI code.

Acceptance:

- One command catalog can drive AppHost interactive/scenario parsing, FastAPI
  models/OpenAPI, and Studio command calls.
- Tests validate command behavior through the command Interface instead of
  three separate adapters.

Progress:

- 2026-07-05: `Application Control Contract v1` added a C++ command catalog,
  exposed it through `openocean_app_host list_control_commands`, and surfaced it
  from FastAPI `/contract`.

## Goal 2: APKG Validation Gate Module

Primary stream: Plugin Infrastructure.

Target:

- Promote the CoreChain `.apkg` gate from pytest-local logic into a reusable
  validation Module and executable, tentatively `openocean_apkg_validator`.
- Make the validator usable by framework tests, plugin authors, and CI.

Current friction:

- The most important product chain gate currently lives as a large Python test
  implementation and custom HTML writer.

Acceptance:

- Validator can inspect `.apkg`, optionally install into a temporary store,
  resolve runtime facts, and emit structured JSON.
- Validator supports a CoreChain self-test path that proves SDK package,
  installer, resolver, process worker, Runner, Cache, RunSnapshot, and Report
  facts through existing framework tools.
- Python tests become adapters over the validator result, not the only place
  where the gate behavior exists.

Progress:

- 2026-07-05: `openocean_apkg_validator validate <package.apkg>` added as the
  first reusable package inspection gate.

## Goal 3: SDK Package Authoring Module

Primary stream: Plugin Infrastructure.

Target:

- Keep the public SDK package-authoring Interface compact while splitting
  internal implementation seams for schema emission, editor YAML, stub
  generation, sample payload generation, APKG digest validation, and registry
  writing.

Current friction:

- `plugin::sdk` is high leverage but its public Interface is wide, and
  `sdk.cpp` concentrates too many unrelated implementation details.

Acceptance:

- Public callers still build/inspect/install packages through a small SDK
  Interface.
- Internal tests can target schema/stub/sample/APKG registry Modules directly.

Progress:

- 2026-07-05: `SDK Package Authoring Module v1` added
  `SdkAuthoringIndex` / `SdkAuthoringArtifact` over generated SDK files so
  schema, stable interface, stub, sample, developer log, runtime binary, digest,
  and protocol facts can be tested from one locality.

## Goal 4: Process Runtime Data Plane Module

Primary stream: Process Runtime / Data Plane.

Target:

- Deepen process-worker request/response materialization behind one plugin data
  plane Interface.
- Treat `ProcessPool`, `ProtocolWorkerRuntime`, `Stable ABI`, and
  `SharedArtifactStore` as adapters or internal implementation Modules.

Current friction:

- Payload envelope facts, protocol facts, artifact descriptors, and snapshot
  facts cross several seams.

Acceptance:

- Command, Python, process worker, and future domain plugin adapters can share
  one data plane Interface.
- Snapshot/cache provenance for payload envelope, artifact descriptor, worker
  digest, and schema/interface hash is generated from one locality.

Progress:

- 2026-07-05: `Process Runtime Data Plane Module v1` added
  `PluginDataPlaneFacts` / `PluginDataPlaneMaterialization` and integrated
  protocol worker snapshot provenance with `data_plane.*` attributes and a
  cache identity fragment.

## Goal 5: Current-Facts Documentation Module

Primary stream: Application Control / Documentation.

Target:

- Create a current-facts documentation Module that renders readable UTF-8
  current facts for humans and agents.

Current friction:

- Some current docs and generated reports show mojibake.
- `py/README.md` still describes the old scenario-only FastAPI v1 path, while
  current code uses an interactive AppHost adapter.

Acceptance:

- Current docs have no mojibake markers.
- FastAPI, AppHost, Studio, SDK, and APKG gate documentation matches current
  code facts.
- A small test or script can detect stale phrases such as scenario-only
  FastAPI claims.

Progress:

- 2026-07-05: `Current-Facts Documentation Module v1` added
  `py/openocean_service/docs_facts.py` and `py/tests/test_current_facts_docs.py`.
  The test gates `py/README.md` plus authoritative docs-repo current fact
  files when the docs repository is checked out next to the code repository.
  `py/README.md` now documents the interactive AppHost FastAPI path, and
  `CODE_FACT_BASELINE.md` now states positive current fact corrections.

## Goal 6: Studio Schema Interpreter Module

Primary stream: Application Control / UI.

Target:

- Move Studio schema parsing, YAML interpretation, payload draft generation,
  widget inference, and socket mutation intent construction out of `App.tsx`
  into a deep Studio Schema Interpreter Module.

Current friction:

- Studio now consumes `editor_yaml`, but YAML parsing, field sorting, default
  payload construction, control inference, and socket mutation intent are
  spread across UI helpers and `App.tsx`.

Acceptance:

- Studio can consume YAML and JSON schema through one schema interpreter
  Interface.
- Bellhop, CoreChain, and future plugin fixtures exercise the same UI
  interpreter.
- `App.tsx` becomes orchestration and rendering, not schema interpretation.

Progress:

- 2026-07-05: `Studio Schema Interpreter v1` extracted YAML/schema field
  parsing, payload defaults, control/sink inference, and handle parsing into
  `ui/src/blueprint/schemaInterpreter.ts`.

## Implementation Order

1. Goal 2: APKG Validation Gate Module.
2. Goal 1: Application Control Module.
3. Goal 6: Studio Schema Interpreter Module.
4. Goal 3: SDK Package Authoring Module.
5. Goal 4: Process Runtime Data Plane Module.
6. Goal 5: Current-Facts Documentation Module.

Goal 2 is first because it provides the acceptance seam for later plugin,
domain, Studio, and data-plane work.
