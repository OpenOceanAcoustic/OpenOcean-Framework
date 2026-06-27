# M07 Builtin Nodes

## Current Scope

Minimal built-in executors for smoke workflows and deterministic tests.

## Current Status

Closed for framework scope.

## Boundary

Do not hide real domain algorithms inside builtin smoke nodes.

## Required Validation

1+1 smoke, missing executor, payload validation, provenance.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
