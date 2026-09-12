# Blueprint Document Cache Consistency Gate v1

Date: 2026-07-11

Status: Verified and committed.

Code commit: `e5acf33 PostM20 fix: enforce blueprint cache consistency`

## Purpose

This slice fixes the reproduced P0 in which a node payload changed while the runtime still reused the previous semantic cache entry. The authoring and execution chain is now:

```text
Versioned BlueprintDocument
-> Atomic Graph Patch
-> ExecutionPlan configuration digest
-> Runtime cache identity
-> Strict compiler gate
-> RunSnapshot / resume audit
```

## BlueprintDocument Contract

`openocean.blueprint_document` v1 is the canonical authoring fact source. It owns the Graph, per-node payloads, graph parameters, revision, and semantic content digest.

- The digest covers canonical Graph, node payload, and parameter content.
- Revision and the digest field itself do not enter the digest.
- Object member order does not change the digest; semantic values do.
- Payloads may only reference nodes that exist in the Graph.
- Large data remains in artifact/shared-memory transports and is not embedded in the document.
- Legacy Graph JSON is accepted for one compatibility period and is projected into an empty-payload document.
- A v1 document carrying a mismatched digest is rejected.

Canonical APIs:

- C++: `set_blueprint_document_json`, `export_blueprint_document_json`
- AppHost: `set_blueprint_document_json`, `export_blueprint_document_json`
- FastAPI: `PUT/GET /sessions/{session_id}/blueprint`

The old Graph APIs are compatibility projections and are no longer internal state authorities.

## Atomic Mutation Rules

`SessionState` stores one `BlueprintDocument`. A patch is applied to a copy, validated as a whole, re-digested, and committed only when every operation succeeds.

- Canonical patches carry `expected_revision`.
- A stale revision is rejected as a conflict.
- A failed multi-operation patch leaves document, revision, and digest unchanged.
- A semantic no-op does not increment revision.
- Active runs continue to reject document mutation.

## Execution And Cache Identity

Each `PlanNode` carries a `configuration_digest`; each `ExecutionPlan` carries the Blueprint digest and revision. Runtime cache identity includes:

- node configuration digest;
- Blueprint content digest;
- plugin/schema/ABI/adapter/mapping facts;
- upstream materialized payload digest.

Payload values are still read from the `BlueprintDocument`; raw payloads are not copied into the plan. RunSnapshot records Blueprint and per-node configuration facts. Resume rejects Blueprint, plan, or version-lock mismatch.

The reproduced cache sequence is a permanent regression test:

```text
1+1 -> cache fill
9+1 -> cache miss and result 10
9+1 again -> cache hit
1+1 again -> original semantic cache entry may be reused
```

## Strict Product Compiler Gate

`OpenOceanEngine` validate and run now construct the same product compile catalog from builtin templates and installed `.apkg` contracts.

```text
require_registered_pin_types = true
enforce_payload_contracts = true
require_external_input_adapters = true
enforce_streaming_contracts = true
enforce_domain_order = false
```

`enforce_domain_order=false` is deliberate: OpenOcean Core remains a general Blueprint simulation framework. It does not reintroduce a fixed water-acoustic workflow. `graph_param` is persisted and hashed, but unsupported runtime parameter bindings are rejected rather than silently ignored.

The legacy `openocean_runtime_host run-sample` product tool was also migrated to `OpenOceanEngine`. It no longer constructs a second Runner path with `relaxed_runtime_compile_options`.

## Design Boundary

This slice does not modify Stable ABI, SharedArtifactStore, ProcessPool, installer behavior, or water-acoustic physical payload definitions. It verifies that those existing boundaries continue to work under the corrected authoring/cache identity model.

## Acceptance

Required verification:

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "blueprint|graph_compiler|runner|cache|openocean_engine|openocean_app_host" --output-on-failure
ctest --preset gcc-debug --output-on-failure
C:\Users\ly\AppData\Local\Programs\Python\Python312\python.exe -m pytest py/tests -q
npm --prefix ui run build
git diff --check
```

Verified on 2026-07-11:

- C++ build completed successfully.
- CTest: `73/73` passed.
- Python/FastAPI: `20/20` passed.
- UI schema interpreter test passed.
- UI TypeScript check and Vite production build passed.
- Installed `.apkg` CoreChain report gate passed after strict compiler payload aggregation was corrected.
- `1+1 -> 9+1` configuration-aware cache regression passed.

The UI build reports a non-blocking warning that the main minified chunk is approximately 543 kB. Bundle splitting is a later UI performance task, not a correctness failure for this Core gate.

## Follow-Up

Only after this gate is verified should the project enter whole-system wiring, fault injection, and soak testing. That next slice must exercise installed `.apkg`, process workers, shared artifacts, cache invalidation, pause/resume, service restart, and repeated long-running workflows.
