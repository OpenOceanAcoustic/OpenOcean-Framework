# OOB SHD Absolute Output Path v1

## Purpose

This slice replaces the demo SHD Writer's project-relative output field with
an explicit local absolute path. The capability belongs to the OOB SHD Writer
plugin contract; Framework Core remains unaware of SHD semantics and does not
gain a generic arbitrary-file-write API.

## Contract

- Plugin: `openocean.demo.oob_shd_writer@1.2.0`.
- Request schema: `oob.shd_writer.request.v2`.
- Field: `output_path`, required string, rendered from APKG editor metadata.
- The path must be a local absolute `.shd` path.
- UNC/network paths, Windows device paths and reserved device names are rejected.
- Protected system roots are rejected.
- Existing symbolic-link or reparse-point traversal is rejected before and
  after parent-directory creation.
- Existing destinations remain protected by `overwrite=false` by default.
- SHD publication retains temporary-file plus atomic-rename behavior.

## Studio Semantics

Studio does not define the field. It reads `output_path`, its widget, group,
description and required flag from the installed APKG. The Chinese label is a
generic field-name translation only. The exact absolute path is stored in the
BlueprintDocument payload, participates in execution/cache identity, and is
reported by worker diagnostics and RunSnapshot provenance.

## Verification Matrix

- Binding contract rejects the retired `relative_path` field.
- Worker contract accepts a local absolute `.shd` path.
- Relative, UNC, device, reserved-name, protected-system and non-SHD paths fail.
- Official SDK builder produces the APKG; no plugin-local package builder is used.
- Browser E2E installs the package, edits `output_path`, runs Compute -> Writer,
  verifies the exact output file and checks Snapshot/Report facts.

## Boundary

This is a local single-user development capability. A future remote or
multi-user service must replace it with a configured export policy or a user
mediated file broker; it must not expose arbitrary server paths over the
network.

## Studio Enum Persistence Fix

The first implementation rendered required enum fields as a controlled HTML
`select` with an empty value but without an empty option. Browsers visually
selected the first enum item even though no GraphPatch had persisted that
value. `plot_type` therefore appeared to be `rectilinear` while the
BlueprintDocument contained no value, and strict validation correctly failed.

The node card and Socket Inspector now render an explicit disabled
`请选择…` option for required enums without a persisted value or schema default.
The first real enum value is written only after an explicit user selection.
Console diagnostics also include `pin_id` and `field_path`, so a missing value
is reported as `sockets.input::plot_type` instead of an anonymous socket error.

Verification evidence: UI unit tests 28/28, production TypeScript/Vite build,
and the real Chromium OOB Compute -> SHD Writer E2E all passed.
