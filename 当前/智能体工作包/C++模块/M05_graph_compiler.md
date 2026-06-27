# M05 Graph Compiler

## Current Scope

Compile Blueprint Graph to ExecutionPlan with diagnostics, topological order, bindings, adapters, and version facts.

## Current Status

Closed with M19 propagation.

## Boundary

Compiler is the only graph-to-runtime bridge.

## Required Validation

Compile success/failure, cycles, missing pins, version/mapping propagation.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
