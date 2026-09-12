# M16 Declarative Mapping Engine

## Current Scope

Safe field mapping operations, edge-level persistence, compiler/runtime/cache/snapshot provenance.

## Current Status

Closed.

## Boundary

No unit_convert/slice/reshape/merge/split physical conversion in core v1.

## Required Validation

Select/default/scale/offset, graph round-trip, cache key changes, deferred op rejection.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
