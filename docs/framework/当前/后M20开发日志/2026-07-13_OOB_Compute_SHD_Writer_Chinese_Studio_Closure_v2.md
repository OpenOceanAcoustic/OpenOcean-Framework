# OOB Compute to SHD Writer Chinese Studio Closure v2

## Status

`Functionally Verified; native process_worker.v3 migration remains pending`

This slice supersedes the v1 field-ownership contract while retaining the v1
document as historical verification evidence. The product goal is a real,
Chinese-language Studio workflow:

```text
OOB Compute
-> complex-field Artifact plus algorithm-produced axes and labels
-> OOB SHD Writer
-> controlled .shd file and ExportRecord
```

## Ownership Boundary

Framework Core owns only Blueprint sockets, Stable ABI envelopes,
ArtifactDescriptor transport, execution, cache, Snapshot and Report. It does
not define OOB result semantics or SHD records.

OOB Compute exposes only facts produced by the algorithm:

- pressure, vertical-velocity and horizontal-velocity complex-field artifacts;
- frequency, theta, source-position, source-depth, receiver-depth and
  receiver-range axes;
- bounded diagnostics and a result summary.

OOB Compute must not expose SHD-format controls. The following values belong
to the SHD Writer node and are edited locally when no upstream connection is
present:

- title;
- plot type;
- attenuation;
- relative output path;
- overwrite policy.

Dimension counts are not transported as duplicate fields. SHD Writer derives
them from axis lengths and the complex-field Artifact shape, then cross-checks
the derived values before writing.

## Blueprint Contract

Studio displays each Compute result as a field-level output socket. SHD Writer
displays matching data inputs on its left and format controls in the node body.
The `Connect Compatible Fields` command may connect compatible algorithm facts,
but it must not connect Writer-local format controls. Every accepted connection
is persisted as an explicit Blueprint edge field binding.

Connection compatibility includes payload type, Artifact dtype, rank, layout
and semantic tags. A field-name match alone is insufficient.

## Chinese Studio Contract

Chinese is the default visible language for the Studio shell, node library,
inspector, runtime controls, output console, diagnostics, Snapshot and Report
entry actions. Stable identifiers remain unchanged and are never translated:

- plugin ID and version;
- node, pin and field IDs;
- schema ID and interface hash;
- diagnostic code and Snapshot attribute key.

Plugin fields use localized editor metadata when present and fall back to the
stable field ID. Connected Writer fields display `由上游提供`; local format
controls remain editable while no run is active.

## SHD Writer Safety Gate

Before publication, SHD Writer rejects:

- non-complex64 or non-rank-3 fields;
- byte-count, shape or digest mismatch;
- axis lengths inconsistent with the Artifact shape;
- non-finite numeric metadata;
- unsupported plot type or field kind;
- absolute, traversing, device or symlink-escaping paths;
- an existing target when overwrite is false.

The file is written to a temporary sibling, flushed and atomically renamed.
Failure must not leave a partial SHD file.

## Acceptance Matrix

```text
official SDK/Builder produces both APKGs
-> Installer registers both packages
-> Chinese Studio discovers Algorithm and Output nodes
-> user drags OOB Compute and OOB SHD Writer
-> user edits Compute input and Writer-local controls
-> user connects the complex field and algorithm labels
-> strict Validate succeeds
-> Runner executes two process plugins
-> Chinese console displays compute, validation and export facts
-> a real SHD file is produced below export_root
-> Snapshot/Report contain package, binding, artifact and export provenance
```

Required regression gates:

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug --output-on-failure
python -m pytest py/tests -q
npm --prefix ui run test
npm --prefix ui run build
npm --prefix ui run test:e2e
git diff --check
```

## Explicit Non-goals

- No SHD schema or physical metadata is added to Framework Core.
- No raw OOB pointer crosses the process boundary.
- No automatic physical conversion or hidden Adapter is introduced.
- No array-element socket expansion is added in this slice.
- Native process_worker.v3 migration remains a separately audited protocol
  slice; this closure must report the actual worker protocol used.

## Verified Evidence

- OOB Compute `1.3.0` no longer exposes title, plot type, attenuation or
  duplicate dimension-count fields.
- OOB SHD Writer `1.1.0` owns SHD controls and derives dimensions from the
  complex-field Artifact shape plus axis lengths.
- Official Builder regenerated `oob_compute.apkg` and
  `oob_shd_writer.apkg`; no plugin-local package builder was introduced.
- Chinese Studio discovered both installed node templates, rendered Writer
  controls in the node, created explicit field bindings, validated and ran the
  graph, and exported a real SHD file below the configured export root.
- Connected input fields display `由上游提供`; stable plugin, node, pin,
  schema and diagnostic identifiers remain untranslated.

Verification results:

```text
Framework CTest:       101/101 passed
OOB plugin CTest:      3/3 passed
Python/FastAPI:        25 passed, 1 intentional skip
UI unit/component:     20/20 passed
UI production build:  passed (chunk-size warning only)
Real Chromium E2E:     1/1 passed
```
