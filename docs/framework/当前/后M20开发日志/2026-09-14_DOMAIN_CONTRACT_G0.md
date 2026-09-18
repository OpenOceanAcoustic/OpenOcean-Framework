# Domain contract G0

Status: Implementing. User defers all tests/E2E/stress execution; compilation,
type checking and static inspection are authorized. Do not claim Verified.

## Ownership

Framework owns generic contract registration, generation, binding and matching.
OpenOcean-Framework-Domain-Marine owns public physical contracts. Field-Core is
an explicit adapter consumer, never the public contract authority.

## Frozen interchange

Descriptor format: `openocean.contract-package.v1`. Root: `format`,
`package: {id, version}`, `dependencies: [{package_id, version, digest}]`,
`contracts: [...]`. Contract: `id`, `version`, `name` (C++/Python identifier),
`namespace` (C++ namespace), `description`, `fields`, optional `validators`.
Field: `id`, `type`, `required` (default true), optional `default`, `unit`,
`min`, `max`, `enum`, `shape`, `role`, `description`, `group`, `advanced`.
Types: string, bool, int64, float64, artifact, ref (`ref` is contract id),
array (`items` is primitive name or contract id). References resolve in the
exact package closure, no ambient import guessing. No arbitrary JSON physical
parameter bag. Data contract identities do not derive from host type names.

Generated C++ specializes `openocean::plugin::ContractTraits<T>` with
`schema()` -> EditorPayloadSpec and emits ADL `openocean_codec`.
For nested generated structs archive codec preserves objects. Python generated
dataclasses inherit ContractModel and expose `__contract__` (descriptor) and
`__package__` (package identity). Framework SDK owns the generic Python base.
Generated optional fields use std::optional / None, arrays std::vector / list.
Generated files are build outputs and not a second hand-maintained source.

SDK additive typed APIs: SdkNodeBuilder.input<T>(port_id, role=""),
output<T>(port_id, role=""), parameters<T>(); generated interface metadata
includes stable port id, direction, schema id/version and explicit role.
Existing explicit schemas remain supported. Whole-object port uses empty
field_path and copies the validated contract object; no accidental empty-path
field projection. Parameters are not data pins.

Matching is backend owned. Analyze before commit; unique legal candidates are
committed as one revision-checked patch, ambiguities returned to UI, occupied
targets never overwritten. Matching never uses display name or iteration order.
Data connections only. Preserve graph scope/cycle validation and edit queue.

## Work packages

Root: generator/Python SDK, integration, build manifests and documentation.
SDK worktree: C++ type binding, contract package/lock and execution identity.
Editor worktree: whole-object metadata, backend matching, AppHost/Service/Studio.
Domain repository: definitions, bridge/providers, plugins and domain examples.
Private module files remain owned by existing targets. Each work package records
compiled/static evidence and unrun regression cases separately.
