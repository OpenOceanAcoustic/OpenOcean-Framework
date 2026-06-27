# M15 Plugin Editor And SDK Metadata Foundation

## Current Scope

Editor-facing plugin specs, payload metadata, schema export, SDK declarations.

## Current Status

Closed; SDK Toolchain v1 extends it post-M20.

## Boundary

Metadata generation must not invent physical payload semantics.

## Required Validation

Editor export, schema ordering, invalid fields, SDK package facts.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
