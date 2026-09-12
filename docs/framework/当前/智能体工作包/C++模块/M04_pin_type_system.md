# M04 Pin Type System

## Current Scope

Typed pins, schema participation, compatibility checks, and diagnostics.

## Current Status

Closed for framework scope.

## Boundary

Do not weaken type checks to pass arbitrary JSON through pins.

## Required Validation

Compatibility matrix, invalid type ids, schema mismatch diagnostics.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
