# M01 Core Datatypes

## Current Scope

Values, units, tensors, signal/data primitives, error/status round-trip, and shared datatypes.

## Current Status

Closed for framework scope.

## Boundary

Do not freeze acoustic universal physical payloads in core types.

## Required Validation

Serialization, validation, numeric edge cases, status propagation.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
