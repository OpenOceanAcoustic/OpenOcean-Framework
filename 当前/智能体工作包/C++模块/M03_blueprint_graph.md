# M03 Blueprint Graph

## Current Scope

User-authored graph model, nodes, pins, edges, metadata, JSON round-trip, edge field bindings.

## Current Status

Closed with version and mapping facts.

## Boundary

Runtime never executes Graph directly; compile to ExecutionPlan first.

## Required Validation

Graph round-trip, invalid references, duplicate ids, edge mapping persistence.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
