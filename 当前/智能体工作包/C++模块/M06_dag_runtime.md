# M06 DAG Runtime

## Current Scope

Run ExecutionPlan, RunContext, executor registry, events, cancellation, cache, snapshot hooks.

## Current Status

Closed for framework scope.

## Boundary

Do not add UI-private state or direct Graph execution.

## Required Validation

Plan validation, executor failure, cancellation, event isolation, cache/snapshot integration.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
