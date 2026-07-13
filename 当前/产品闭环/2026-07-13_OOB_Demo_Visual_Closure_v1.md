# OOB Demo Plugin Visual Closure v1

Date: 2026-07-13
Status: Functionally Verified / Full Regression Passed

## Product Goal

The immediate product gate is deliberately narrow:

```text
external OOB project -> exported SDK -> compressed APKG -> installer
-> Studio drag/drop -> OOB Demo -> OOB Artifact Adapter -> File Export
-> validated run -> exported artifact -> RunSnapshot
```

OOB is an external SDK demonstration. It is not a Framework domain module and
the Core must not define its private algorithm or physical payload fields.

## Ownership

- Framework owns BlueprintDocument, socket validation, Runner, process
  isolation, artifact transport, cache and RunSnapshot.
- OOB owns its request, result and artifact descriptor schema.
- OOB Artifact Adapter and File Export are ordinary process APKG plugins.
- Text, number, enum and path controls are Studio renderers for unconnected
  payload fields. They are not Blueprint nodes.
- Export paths are relative to a configured export root.

## Acceptance

The slice is accepted only after a real browser can install/discover the three
packages, drag them onto the canvas, connect field sockets, edit unconnected
payload fields, validate, run and verify the exported file digest against the
RunSnapshot. Tests must also reject incompatible sockets, missing required
fields, path traversal, overwrite conflicts and active-run graph edits.

PBE language, scheduler, debugger and release expansion is frozen while this
closure is active. Existing code remains available but cannot block the OOB
product gate.

## 2026-07-13 Evidence

- Copyable SDK consumed by an independent CMake project via
  `find_package(OpenOceanSDK)`.
- Three compressed APKG archives generated and installed as ordinary process
  plugins. Registry identities are `openocean.demo.oob`,
  `openocean.demo.oob_artifact_adapter`, and
  `openocean.official.file_export`; no Framework Bellhop product node exists.
- AppHost-only chain completed through the same Engine API used by FastAPI:
  OOB Demo -> OOB Artifact Adapter -> File Export.
- Exported `results/oob-output.dat`: 128 bytes, SHA-256
  `e1312aa2f532b2c9519b30ca083b48ffd3baccfb4dd98a068c1486dc8c53ce5c`.
- RunSnapshot, HTML Report, and `.ootrace` were generated.
- Real Chromium/Playwright chain passed through FastAPI and interactive
  AppHost: install three compressed packages, create a session, drag three
  ordinary plugin nodes, edit inline payload fields, connect two field sockets,
  validate, run, and verify the exported file and SHA-256.
- The browser run exposed and closed three cross-layer defects: FastAPI only
  accepted directory APKG v1, Windows staging paths embedded long plugin IDs,
  and a new session's canonical BlueprintDocument was overwritten by an empty
  Python compatibility projection.
- Node creation now atomically materializes plugin schema defaults into
  BlueprintDocument. Keeping a displayed default no longer causes strict
  validation to report a missing required field.
- Full regression evidence: CTest 100/100, Python 24 passed with 1 intentional
  skip, UI production build passed, and both real Chromium E2E scenarios
  passed. This does not claim release certification or PBE completion.
