# M01 Core Datatypes

## Current Scope

Values, units, tensors, parameters, error/status round-trip, and domain-neutral shared datatypes.

## Current Status

Closed for framework scope.

## Boundary

Do not add signal-domain or acoustic physical payloads to Core types. Domain
data must use plugin-owned schemas and ArtifactDescriptor contracts.

## Required Validation

Serialization, validation, numeric edge cases, status propagation.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
