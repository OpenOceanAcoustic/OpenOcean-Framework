# M13 Payload Schema And Adapter Contracts

## Current Scope

PayloadSchema, ArtifactRef, FieldBinding, AdapterManifest, direct/mapping/adapter/refusal paths.

## Current Status

Closed for framework scope.

## Boundary

No universal acoustic physical data object.

## Required Validation

Schema validation, adapter lookup, mapping safety, structured refusal.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
