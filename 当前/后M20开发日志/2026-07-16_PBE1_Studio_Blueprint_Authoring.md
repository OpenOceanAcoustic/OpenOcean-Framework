# PBE-1 Studio Blueprint Authoring v1

Date: 2026-07-16

Status: Functional Gate Verified; Production Certification Pending

## Goal

Close the gap between “the backend supports hybrid control flow” and “a user
can construct that flow in Studio”. The acceptance path must use visible
React Flow drag/drop and socket gestures, not test-only graph mutation calls.

## Implemented

- Replaced all five direct exec-edge HTTP mutations in the real OOB browser
  acceptance with mouse-driven handle connections.
- Kept plugin exec input/output sockets together above the recursive payload
  field tree, with larger and visually distinct handles.
- Added edge right-click deletion while retaining Delete/Backspace support.
- Reloaded authoritative BlueprintDocument state after rejected exec, data or
  compatible-field connection mutations.
- Added the complete Entry/Branch/Sequence/ForEach/While/Continue/Break/Phi/
  Return palette contract to Studio tests.
- Fixed a Windows file-backed state race by locking reads together with atomic
  session/run record replacement.

## Functional Evidence

- C++ Debug build and CTest: 97/97 passed.
- Python service tests: 31 passed, 1 intentionally skipped.
- Studio Vitest: 47/47 passed; TypeScript/Vite production build passed.
- Mock shell Playwright: 4/4 passed.
- Real service Chromium: 4/4 passed, including complete Flow palette/Sequence
  authoring, composite OOB, hybrid OOB and the original OOB visual closure.
- File-backed state concurrency regression: passed.
- The acceptance source contains no graph mutation HTTP call.
- True branch output: 4,092,088 bytes, SHA-256
  `cf49fb59458662c36325c22b6eb1174ed7a2e777b3d5ee9bc1b40696a58fe88d`.
- False branch skips OOB Compute and SHD Writer and creates no output file.
- The Flow gate visibly creates all nine Core flow templates, checks their
  sockets, confirms semantic node deletion, right-clicks a backend edge for
  deletion, reconnects it, and runs Entry -> Sequence -> three Returns.

Vite still reports a 654.55 kB main JavaScript chunk. Code splitting remains a
PBE-08 performance follow-up. LCOV and sanitizer certification remain outside
this functional closure.

## Architecture Boundary

Studio remains a client of FastAPI/AppHost/OpenOceanEngine. It does not own
control-flow semantics, edit the plugin registry, call Runner directly, or
hard-code OOB fields. Core Flow templates and APKG plugin templates remain
separate catalogs projected into one node library.

Stable design and audit details:

`当前/宏大里程碑/PBE-1_Production_Blueprint_Engine/PBE-08_STUDIO_BLUEPRINT_AUTHORING_CLOSURE.md`
