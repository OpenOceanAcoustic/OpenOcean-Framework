# M12 Control Flow

## Current Scope

If, ForEach, While, SubWorkflow, iteration provenance, child ExecutionPlan scheduling.

## Current Status

Closed for framework scope.

## Boundary

No full UI debugging in core milestone.

## Required Validation

Branching, loop guard, cancellation, child plan failure, snapshot attributes.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
