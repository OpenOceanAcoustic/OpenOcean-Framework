# PBE-05 Blueprint Language v1 Design

Date: 2026-07-12
Status: Implementing

## Purpose

PBE-05 replaces runtime-injected subworkflow plans with project-owned typed
callable assets and a compiled language program:

```text
BlueprintAsset v2 -> BlueprintProgramCompiler -> ExecutionPlan v3
-> BlueprintLanguageRuntime -> Runner -> RunSnapshot v3 / Trace
```

The Core remains a generic Blueprint simulation engine. Payload schemas and
physical semantics remain plugin-owned.

## Fixed Semantics

- Assets are `workflow_blueprint`, `function_blueprint`, or
  `blueprint_interface` and reference one another only by AssetId.
- Callables are `pure_function`, `procedure`, or `event_handler`.
- Interface dispatch is resolved statically during compilation. Runtime
  implementation replacement is forbidden.
- Direct and indirect recursion are rejected; Runtime also limits depth to 64.
- Function calls are synchronous. Waiting and asynchronous interaction use
  PBE-04 event interfaces.
- CallFrame data is namespaced by deterministic call-site paths. Large values
  remain artifact descriptors and are not copied into language metadata.
- Explicit state is addressed by root asset, call-site path, and state id.
  Writes commit atomically after successful invocation and roll back on failure.
- State reads materialize the declared default without committing it, and each
  write is checked against the declaration's byte budget before publication.
- Interface calls in both the root workflow and nested function assets are
  rewritten to the validated static implementation during program compilation.
- Pure callable cache identity includes program/callable digests, call site,
  typed input digests, and existing Runtime version facts.
- Pause is observed at callable or simulation activation boundaries. Internal
  stepping belongs to PBE-06.

## Durable Contracts

- BlueprintAsset v2 carries typed language declarations; v1 `blueprint`
  assets migrate to `workflow_blueprint`.
- ExecutionPlan v3 carries compiled callables, call sites, interface bindings,
  language digest, and state declarations. Plans v1/v2 remain readable.
- Simulation checkpoint v2 carries bounded language-state records and accepts
  checkpoint v1 on read.
- RunSnapshot v3 records language program facts and accepts v1/v2 on read.

## Safety Boundaries

- One StateCell is limited to 1 MiB and one run to 64 MiB.
- Function outputs publish only after successful completion.
- Failed nested invocation cannot commit pending language state.
- Interface asset, method, implementation type, digest, and signature are
  verified before Runtime.
- Plugins execute through existing executor/process boundaries and cannot read
  CallFrame private storage.

## Open Certification

Functional Debug, Python and UI gates are required for this slice. LCOV and
sanitizer certification remain separate closure evidence; PBE-05 cannot be
marked Verified until those gates are measured successfully.
