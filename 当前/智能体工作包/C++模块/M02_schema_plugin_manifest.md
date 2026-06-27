# M02 Schema And Plugin Manifest

## Current Scope

Plugin manifest, schema ids/versions, ABI facts, registry identity, and multi-version coexistence.

## Current Status

Closed with M19 version governance.

## Boundary

No plugin id-only registry overwrite; version facts must remain auditable.

## Required Validation

Manifest validation, duplicate rejection, multi-version lookup, version diagnostics.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
