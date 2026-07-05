# Process Runtime Data Plane Module v1

Status: Implemented, awaiting full regression verification

## Purpose

This slice starts the fifth implementation-order completeness goal:
Process Runtime Data Plane Module.

The framework already had working process workers, process pools, Stable ABI
payload envelopes, and shared artifact descriptors. The missing piece was a
single locality that could materialize these facts for cache and snapshot
provenance.

This slice adds that locality:

```text
ProcessPoolKey
  + PayloadEnvelope
  + ArtifactDescriptor
  -> PluginDataPlaneMaterialization
  -> snapshot attributes + cache identity fragment
```

## Code Facts

- New module header:
  - `cpp/include/openocean/process/plugin_data_plane.hpp`
- New module implementation:
  - `cpp/src/process/plugin_data_plane.cpp`
- Runtime integration:
  - `cpp/src/process/protocol_worker_runtime.cpp`
- New unit test:
  - `cpp/tests/unit/process/test_plugin_data_plane.cpp`
- Updated runtime snapshot test:
  - `cpp/tests/unit/process/test_protocol_worker_runtime.cpp`

## New API Surface

- `PluginDataPlaneFacts`
  - input facts: worker key, optional input/output `PayloadEnvelope`, output
    `ArtifactDescriptor` list, and small declarative attributes.
- `PluginDataPlaneMaterialization`
  - output facts: `snapshot_attributes`, `cache_identity_fragment`, validation
    diagnostics.
- `materialize_plugin_data_plane(facts)`
  - validates worker/envelope/artifact facts and produces a stable data-plane
    provenance view.
- `plugin_data_plane_envelope_attributes(envelope, prefix)`
  - emits stable ABI envelope attributes under a caller-owned prefix.

## Runtime Integration

`ProtocolWorkerRuntime` still preserves the existing `process.worker.*`
snapshot keys for compatibility. It now also emits `data_plane.*` facts from
the new module:

- `data_plane.worker.*`
- `data_plane.output.envelope.*`
- `data_plane.output.artifact.N.*`
- `data_plane.cache_identity_fragment`

This means future command, Python, process worker, and domain plugin adapters
can converge on one provenance materializer without changing Runner,
RunSnapshot, or plugin process execution semantics.

## Design Boundary

This slice does not change:

- process worker protocol messages;
- process pool scheduling or lifecycle;
- shared memory allocation ownership;
- plugin SDK authoring;
- Bellhop or water-acoustic physical payload fields;
- FastAPI/UI contracts.

It is a provenance and cache-fact consolidation slice, not a new runtime
transport.

## Defensive Rules

- Invalid `ProcessPoolKey` facts produce data-plane diagnostics.
- Invalid `PayloadEnvelope` facts produce input/output envelope diagnostics.
- Invalid artifact descriptors produce artifact diagnostics.
- Cache identity fragment is only emitted when materialization validation
  succeeds.
- Stable ABI and artifact facts are not expanded into large payload content;
  only summaries, digests, schema/interface facts, and descriptors are emitted.

## Acceptance

Executed targeted verification:

```powershell
cmake --build --preset gcc-debug --target test_plugin_data_plane test_protocol_worker_runtime
ctest --preset gcc-debug -R "test_plugin_data_plane|test_protocol_worker_runtime" --output-on-failure
```

Observed result:

- New `test_plugin_data_plane` passes.
- Existing protocol worker runtime snapshot tests pass with new `data_plane.*`
  assertions.

## Follow-ups

- Let command runtime and Python worker runtime use the same materializer for
  payload/artifact/cache facts.
- Consider exposing data-plane materialization in APKG validator reports once
  plugin package validation starts checking runtime provenance expectations.
- Keep large binary payloads out of snapshot/report; only descriptors and
  digests belong in the fact plane.
