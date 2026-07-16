# PBE-08 Studio Blueprint Authoring Closure v1

Date: 2026-07-16

Status: Functional Gate Verified; PBE-08 Production Certification Pending

## 1. Purpose

This closure proves that a user can author and run one hybrid blueprint through
visible Studio interactions:

```text
Dataflow field edges + Framework exec edges
-> installed OOB process plugin
-> installed OOB SHD Writer process plugin
-> Validate -> Runner -> Snapshot / Trace / SHD
```

The browser test may use read-only HTTP calls to inspect BlueprintDocument,
RunSnapshot and Trace. It must not call graph mutation endpoints to create
nodes or edges. Node creation, field editing and both edge kinds are performed
through the visible Studio controls.

## 2. Sources of Truth

- Plugin card names, versions, categories, fields, widgets and data sockets
  come from installed `.apkg` manifests and editor/interface metadata.
- `Flow.*` templates come from the Core node-template catalog. They are not
  plugin registry entries and are not encoded in OOB packages.
- `BlueprintDocument` returned by the backend is authoritative after every
  mutation. React Flow nodes and edges are projections only.
- Compiler diagnostics are authoritative for graph legality. Studio preflight
  only gives earlier feedback.
- RunSnapshot is the persistent run fact source. Trace and Console provide
  diagnostic evidence but cannot rewrite run facts.

## 3. Authoring Contract

Studio exposes `dataflow` and `hybrid_token` as explicit graph modes. Adding an
exec edge never silently changes the mode.

The Core palette contains:

```text
Flow.Entry     Flow.Branch    Flow.Sequence
Flow.ForEach   Flow.While     Flow.Continue
Flow.Break     Flow.Phi       Flow.Return
```

Data sockets use field-level APKG contracts. Exec sockets use a distinct
shape, style and hit target. Studio rejects mixed endpoints immediately, while
the backend and Compiler still perform the final direction, fan-out and graph
validation.

All graph mutations remain revision-aware and atomic:

- template drag/drop calls the high-level node creation contract;
- exec drag calls `connect_exec_sockets`;
- data drag calls `connect_blueprint_sockets`;
- field controls update `BlueprintDocument.node_payloads`;
- Delete/Backspace or the edge context menu calls the backend connection
  removal contract;
- failed connections reload the current BlueprintDocument so no local ghost
  edge survives a stale revision or rejected contract.

During a running or paused run, node movement, field editing and edge mutation
are disabled.

## 4. Verified OOB Flow

The functional acceptance graph is:

```text
Flow.Entry -> Flow.Branch
  Then -> OOB Compute -> OOB SHD Writer -> Flow.Return
  Else ---------------------------------> Flow.Return
```

The user visibly drags every node and edge. OOB fields and SHD Writer fields
remain APKG-owned. The Core owns only token scheduling, context, data mapping,
artifact transport and audit facts.

True branch requirements:

- OOB Compute and SHD Writer execute as separate process plugins;
- a 4,092,088-byte SHD is produced;
- SHA-256 is
  `cf49fb59458662c36325c22b6eb1174ed7a2e777b3d5ee9bc1b40696a58fe88d`;
- Snapshot records plugin/package/Stable ABI/export facts;
- Trace records process worker requested/completed events;
- the false Return is `skipped_by_control`.

False branch requirements:

- OOB Compute and SHD Writer are not activated;
- no false-branch SHD exists;
- Snapshot and Trace explicitly record the skipped nodes;
- the false Return completes.

Exec tokens never enter Stable ABI payloads or plugin private memory.

## 5. Defensive Fixes Included

- Process plugin cards keep exec input and output sockets in one always-visible
  control bar, so tall recursive payload cards do not hide the output handle.
- Edges can be removed with keyboard deletion or a visible right-click action.
- Connection failures restore the backend document revision and discard local
  speculative state.
- File-backed FastAPI session/run reads share the store lock used by atomic
  replacement, preventing Windows readers from observing a transient `.tmp`
  state during rapid Studio edits.
- The palette test enumerates the complete Core flow-node set and continues to
  exclude historical `Language.Entry/Return` templates from the plugin list.

## 6. Boundaries And Remaining Work

This gate does not mark all PBE-08 work complete. Remaining production closure
includes per-asset viewport persistence, language-contract editing, recovery
UX, large-trace virtualization, line/branch coverage and sanitizer evidence.

Sequence, ForEach, While, Continue, Break and Phi remain Core templates and
have runtime/compiler tests. A real browser gate now verifies all nine template
cards and sockets and runs Entry -> Sequence -> three Returns without a plugin.
ForEach/While/Break/Continue/Phi execution remains certified by deterministic
Core fixtures rather than repeatedly running the expensive OOB algorithm.

No WebSocket, pybind, plugin-private breakpoint, water-acoustic Core contract
or new Stable ABI is introduced by this closure.
