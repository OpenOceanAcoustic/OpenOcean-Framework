# M17 Runner API

## Current Scope

Product API for compile/run, options, diagnostics, cache root, snapshot output, event isolation.

## Current Status

Closed.

## Boundary

CLI/UI/SDK should not build a second GraphCompiler+DAGExecutor path.

## Required Validation

Compile/run, invalid request, cache reuse, mapping through product entry.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
