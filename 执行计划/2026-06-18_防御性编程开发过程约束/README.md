# OpenOcean Defensive Programming Development Gate

Date: 2026-06-18  
Scope: all implementation agents working on OpenOcean milestones from M02 onward  
Status: mandatory process constraint

## 1. Decision

All milestone development must use defensive programming as the default posture.

For OpenOcean this means:

```text
Do not trust caller input.
Do not silently accept malformed contracts.
Do not hide invalid state behind permissive defaults.
Do not let UI, SDK, Python, Runtime, Cache, or Compiler bypass canonical contracts.
Always make failures observable through structured diagnostics and tests.
```

This document is a process gate. It does not replace milestone requirements; it
adds required checks before an agent can report a milestone slice as complete.

## 2. Required Defensive Checks

Every public contract or milestone API must define:

- Required fields and stable IDs.
- Default values and whether missing values are allowed.
- Version or compatibility behavior.
- Ownership and lifetime expectations.
- Error reporting path.
- Round-trip behavior if serialized.
- Negative behavior for malformed input.

For graph, schema, manifest, pin type, compiler, runtime, cache, plugin, Python,
and UI integration work, defensive checks are mandatory.

## 3. Error Handling Requirements

Agents must prefer explicit failure over silent recovery.

Allowed:

- Return an empty object only for parse failure compatibility, if existing API already does so.
- Accumulate multiple diagnostics when validating user-authored contracts.
- Provide a safe no-op only when the result is documented and tested.

Required:

- Diagnostics must include `code`, `message`, and when applicable `node_id`,
  `pin_id`, `field_path`, `adapter_id`, or `suggestion`.
- Validation APIs must not return only `bool` when users or UI need actionable feedback.
- JSON parsing must reject discarded, non-object, or wrong-shape inputs safely.
- Enum conversion must have explicit fallback behavior and tests.
- Missing required IDs must be reported, not invented.

Forbidden:

- Swallowing errors without diagnostics.
- Treating arbitrary JSON, Python dict, kwargs, or large ParameterSet as a replacement for canonical contracts.
- Using permissive defaults to make invalid workflows compile.
- Reaching into Runtime/private objects from Graph/UI/SDK contracts.

## 4. Test Requirements

Every milestone slice must include:

- Happy-path test.
- At least one malformed input test.
- At least one missing required field or missing dependency test.
- Round-trip test for serialized contracts.
- Diagnostic precision test for user-visible failures.
- Regression test for any changed public contract.

For C++ work, default validation remains:

```powershell
cmake -S . -B build
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

If a narrower test is run during development, the final report must still state
whether the root gate was run.

## 5. Code Review Checklist

Reviewers and agents must inspect:

- Are all externally supplied IDs validated?
- Can duplicate IDs, dangling references, and mismatched edge/pin types be detected?
- Can malformed JSON or unknown enum strings crash the process?
- Are public headers exposing only stable contracts?
- Are ADL JSON functions declared beside their types and tested?
- Does the implementation avoid SDK/private/runtime types at Graph and UI boundaries?
- Are errors actionable for UI highlighting?
- Are ownership, nullability, and lifetime assumptions visible in API shape or tests?
- Did the change add broad abstractions without a real invariant?

## 6. Milestone-Specific Notes

### M02 Schema / Plugin Manifest

- Schema and Manifest must stay separate.
- Unknown capability, role, schema, or ABI version must produce diagnostics.
- JSON round-trip must not lose contract fields.

### M03 Blueprint Graph

- Graph must reject duplicate node IDs, duplicate edge IDs, dangling pins, and edge kind mismatches.
- UI metadata must be separable from execution contract.
- `schema_id`, `contract_version`, `adapter_id`, and `dataset_mapping_id` must round-trip.

### M04 Pin Type System

- PinType must validate canonical contracts, not C++ or Python private types.
- Unsafe or complex conversions must require explicit conversion nodes.
- Unit, coordinate, signal domain, capability, and sampling mismatches must be diagnosable.

### M05 Graph Compiler

- Compiler must not execute plugin algorithms.
- ExecutionPlan must not reference developer private types.
- All compile failures must point to node, pin, field, adapter, or mapping context.

## 7. Agent Completion Rule

An agent may not mark a milestone slice complete unless it reports:

1. Which defensive checks were added.
2. Which negative tests were added.
3. Which diagnostics now carry precise context.
4. Which build/test gates were run.
5. Any remaining malformed input or boundary cases not covered.
