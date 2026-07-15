# 2026-07-15 Core Water-Acoustics Legacy Removal v1

## Goal

Before v0.0.1, remove every historical water-acoustics workflow concept from
Framework Core. Water-acoustics semantics remain valid only inside external SDK
plugins such as OOB and their schemas, semantic tags, adapters, and workers.

## Core Contract After Cleanup

```text
BlueprintDocument
-> schema/type/unit/shape/semantic-tag validation
-> GraphCompiler
-> ExecutionPlan
-> Runner
-> process plugin / Stable ABI / ArtifactDescriptor
-> RunSnapshot
```

Core does not know sonar-equation ordering, propagation products, Bellhop
payloads, coherent pressure, transmission loss, noise/reverberation roles, or
SHD semantics.

## Removal Scope

1. Delete SonarRole, NodePayloadContract, RoleGraphValidator, and role fields
   from ArtifactRef and shared-artifact allocation.
2. Remove acoustic DomainRole, Capability, SignalDomain,
   PropagationProductType, and CoherenceMode from Core pin contracts.
3. Reduce PinType compatibility to generic schema/type/version/unit,
   coordinate, and sampling constraints. Plugin field contracts continue to
   carry dtype, shape, semantic tags, and adapter compatibility.
4. Remove acoustic role/capability/physical-assumption validation from plugin
   manifests and editor metadata. Package node classification uses the generic
   PluginNodeRole contract.
5. Delete the Framework-owned Bellhop package factory, builder command, smoke
   payload, and Bellhop-specific RuntimeHost naming. OOB packages are produced
   only by the external plugin project through the generic SDK/builder path.
6. Delete the historical `openocean::signal` channel/frame/result module. Its
   pressure/particle-velocity channel enumeration was a water-acoustics domain
   contract disguised as Core infrastructure and had no production consumers.
   Generic streaming data uses plugin schemas, Stable ABI payloads and
   ArtifactDescriptor instead.
7. Remove pressure-specific builtin units (`Pa`/`uPa`) from the Core unit
   adapter catalog. Domain plugins may declare those units in their own field
   contracts and provide an explicit adapter when conversion is required.
8. Replace Framework-owned sonar examples and test fixtures with generic data
   pipelines so future agents cannot infer a mandatory acoustic workflow from
   test names.

## Acceptance

- No Framework-owned water-acoustics identifiers remain in `cpp/include`,
  `cpp/src`, Framework tools, examples, or test fixtures. Third-party Catch2's
  `sonarqube` reporter name is unrelated and excluded from this audit.
- OOB Compute and SHD Writer continue to build from the exported SDK and run as
  external .apkg processes.
- C++ full build/tests, Python tests, Studio tests/build, and the real OOB
  browser closure pass.
- Current fact documents state that all physical water-acoustics contracts are
  plugin-owned.

## Verification Record

- Framework production headers, sources, tools and generic examples contain no
  Framework-owned sonar, propagation, pressure-field or Bellhop workflow
  contract.
- Generic C++ test fixtures use neutral tensor/data names. The FastAPI suite no
  longer builds or installs the historical Bellhop fixture; generic service
  coverage uses the CoreChain package.
- OOB-specific field names remain only in the external OOB plugin integration
  and Studio demo. They are plugin-owned schema facts, not Core contracts.
- `cmake --build --preset gcc-debug`: passed.
- `ctest --preset gcc-debug --output-on-failure`: 93/93 passed.
- Final fixture migration regression: 7/7 affected C++ tests passed.
- FastAPI regression: 27 passed, 1 skipped.
- External OOB SDK binding contract: 1/1 passed against the exported SDK.
