# OOB Complex Field to SHD Writer Closure v1

## Status

`Functionally Verified; native process_worker.v3 envelope migration pending`

This slice supersedes the earlier product-demo interpretation in which the OOB
compute worker called `Interface::export_result()` / `Interface::export_shd()`
and returned the materialized `.shd` as its primary result.

The corrected product chain is:

```text
OOB Compute Plugin
-> Framework-owned ComplexField SharedArtifact + typed metadata
-> OOB SHD Writer Plugin
-> controlled .shd output + ExportRecord
```

## Architectural Boundary

- OOB Compute owns numerical calculation only.
- A raw `std::complex<float>*` never crosses a process boundary.
- Before the OOB interface is destroyed, the worker copies the computed field
  into a Framework-allocated shared artifact and commits its digest.
- The shared field layout is `complex64`, little-endian interleaved real/imag,
  row-major, shape `[source_depth, receiver_depth_per_range, receiver_range]`.
- Stable ABI transports only the artifact descriptor and the metadata needed
  to interpret it.
- OOB SHD Writer is a separate process plugin and `.apkg`; it maps the field
  read-only, validates layout and metadata, and writes one SHD file under the
  configured export root.
- SHD remains an OOB-domain format. Framework Core does not define SHD headers
  or acoustic field semantics.

## Public Plugin Contracts

OOB Compute exposes `pressure_field`, optional vertical/horizontal velocity
fields, title, plot type, frequency, attenuation, coordinate axes and explicit
dimension counts. OOB SHD Writer consumes one selected field, the matching
metadata, `field_kind`, `relative_path`, and `overwrite`.

Studio must display these as ordinary field sockets. It may offer a
`Connect Compatible Fields` action, but that action must create explicit
Blueprint edge field bindings; it cannot retain a private UI-only connection.

## Safety Requirements

The writer rejects dtype/rank/layout mismatches, byte-count or digest mismatch,
axis/count inconsistency, non-finite metadata, unsupported plot types, semantic
field-kind mismatch, absolute paths, traversal, device paths, symlink escape,
and overwrite without explicit permission. File publication uses a temporary
file, flush and atomic rename.

## Acceptance

```text
build SDK
-> build oob_compute.apkg and oob_shd_writer.apkg with the official Builder
-> validate and install both packages
-> drag both Studio nodes
-> connect field plus SHD metadata
-> run through Runner
-> produce and parse a real .shd
-> verify complex samples, dimensions, digest, Snapshot, Report and Console
```

The legacy OOB `export_shd()` implementation is comparison evidence only and
must not be called by the new compute-worker path.

## Verified Implementation Facts

- Official Builder produced `oob_compute.apkg` and `oob_shd_writer.apkg`;
  neither plugin owns a custom ZIP/package builder.
- Installer accepted both packages into a clean plugin store.
- AppHost created the two nodes from installed templates, created the explicit
  `pressure_field -> field` binding, and atomically added 15 compatible SHD
  metadata bindings.
- Runner completed both process nodes and produced Snapshot, HTML Report and
  `.ootrace` artifacts.
- OOB Compute copied its process-private `u_AllSources` data into a
  Framework-owned `complex64` SharedArtifact before the OOB interface was
  destroyed. The compute path does not invoke `export_shd()`.
- OOB SHD Writer emitted `results/oob-demo.shd` with 4,092,088 bytes and
  SHA-256 `002822d903d0da97439c369e6760828c46f6d0d63de87154fe20c9618c46a175`.
- Rectilinear and irregular SHD layouts are separately tested. Irregular SHD
  preserves the full receiver-depth header axis while writing one depth record
  per range, matching the existing OOB/Bellhop convention.
- Real Chromium E2E installed both packages, dragged both nodes, dragged the
  pressure socket, bulk-connected compatible metadata, ran the graph and
  verified the exported SHD and report.

## Deliberate Remaining Gap

The installed package metadata contains Stable ABI v1 schema/interface hashes,
and the field data plane is Framework-owned shared memory. However, the worker
control protocol observed in RunSnapshot is still
`openocean.process_worker.v2`; input/output control payloads are JSON rather
than native `PayloadEnvelope` binary messages. Therefore this slice must not be
reported as a completed `process_worker.v3` migration.

The next protocol slice must make Runtime encode the installed input schema to
an envelope, make both workers decode/encode through exported SDK codecs, and
make Runtime decode the output envelope before field mapping. Until then:

- the executable product demo is valid and auditable;
- shared-memory complex field transport is valid;
- Stable ABI package metadata is valid;
- native v3 envelope transport remains pending.

## Verification Evidence

```text
Framework CTest:       101/101 passed
OOB plugin CTest:      3/3 passed
Python/FastAPI:        25 passed, 1 intentional skip
UI unit/component:     19/19 passed
UI production build:  passed (chunk-size warning only)
Real Chromium E2E:     1/1 passed
APKG static validator: Compute passed; SHD Writer passed
```

## Verification Commands

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug --output-on-failure
python -m pytest py/tests -q
npm --prefix ui run test
npm --prefix ui run build
npm --prefix ui run test:e2e
git diff --check
```
