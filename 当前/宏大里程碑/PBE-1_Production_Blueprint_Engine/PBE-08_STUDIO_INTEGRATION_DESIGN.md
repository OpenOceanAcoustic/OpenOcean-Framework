# PBE-08 OpenOcean Studio Integration v1

Date: 2026-07-13
Status: Implementing

## Purpose

PBE-08 turns the existing React Flow OOB demonstration into the daily-use
authoring, execution and debugging surface for the Production Blueprint Engine.
Studio remains a client of the product contracts:

```text
OpenOcean Studio
  -> FastAPI Control Plane
  -> Interactive AppHost
  -> OpenOceanEngine
  -> Runner / Project / DebugSession / Trace
```

Studio must never call Runner, Runtime, ProcessPool, SharedArtifactStore or a
plugin worker directly.

## Workspace

The v1 workspace uses a fixed, resizable layout rather than arbitrary docking:

```text
Top Command Bar
Left: Project Explorer / Node Library
Center: multi-asset Blueprint tabs
Right: Inspector / Breakpoints / Watch / Call Stack
Bottom: Problems / Output / History / Trace / Simulation
```

Each open asset has a stable AssetId, one bound Engine session, a document
revision, an authoring digest, an execution digest, selection state and viewport
state. Project assets are the durable authoring source; Scratch Session remains
available only as a compatibility workflow.

## Authoring And Execution Identity

`BlueprintDocument.content_digest` continues to cover the complete authoring
document, including node position, comments and UI metadata. A new computed
`execution_digest` excludes presentation-only facts and covers all executable
graph, payload, parameter, mapping, adapter, language and simulation semantics.

- Project journal, Undo/Redo and semantic authoring audit use content digest.
- ExecutionPlan, runtime cache and resume compatibility use execution digest.
- RunSnapshot records both digests.
- Payload, mapping, adapter or executable contract changes must change the
  execution digest; moving a node must not.

Node metadata updates use a revision-aware atomic patch and never require the
client to replace the complete node.

## Project And Transaction UX

Studio exposes workflow, function and interface assets, dependencies, read-only
state, recovery candidates and trash. Create, rename, delete, restore, language
contract changes and graph mutations are Engine-owned transactions. Undo/Redo
always uses the durable journal; the browser does not maintain a second semantic
history.

A stale revision is a visible conflict. Studio preserves the local viewport,
blocks the mutation and requires an explicit reload; it never silently overwrites
the current project asset.

## Runtime And Debugging

Incremental Engine events drive live node state. RunSnapshot corrects the final
state. Nodes expose before/after breakpoints; event interfaces expose event
breakpoints. Debug controls are Continue, Step Into, Step Over, Step Event and
Cancel. Watch values are bounded schema previews, and Call Stack frames navigate
to their AssetId/call-site/node.

Process plugins remain opaque between call boundaries. Studio never evaluates
arbitrary expressions or reads plugin-private memory.

## Trace And Simulation

During a run, Studio uses `events_since`. After trace finalization, it reads a
bounded run-owned Trace page. Arbitrary filesystem trace paths are forbidden.
Timeline lanes are runtime, node, cache, process, artifact, scheduler, control,
diagnostic and debug. Dropped telemetry and rejected critical events are shown
as diagnostics.

Simulation controls expose current simulation time, event counts, external-event
submission/input closure and Debug Step Event. PBE-08 does not introduce a
global Tick or a time-scale control.

## Acceptance

- Multiple workflow/function/interface assets can be opened without session
  state crossing between tabs.
- Position persistence, transaction Undo/Redo and project reopen are durable.
- Layout changes do not invalidate execution cache identity.
- Runtime events highlight nodes and terminal Snapshot state wins.
- A complete debug run supports breakpoint, Watch, Call Stack, stepping and
  continue through FastAPI only.
- A completed trace can be filtered and paged without exposing arbitrary files.
- A 500-node/1000-edge fixture remains usable and does not overlap controls.
- C++, Python and TypeScript tests pass; new logic reaches the PBE-1 95% line and
  90% branch coverage gates before the phase becomes Verified.

## Boundaries

PBE-08 is a local single-user Web Studio. It does not add Electron, WebSocket,
free docking, multiplayer, remote deployment, plugin marketplace, domain-specific
plots or acoustic physical contracts. Product packaging belongs to PBE-09.

