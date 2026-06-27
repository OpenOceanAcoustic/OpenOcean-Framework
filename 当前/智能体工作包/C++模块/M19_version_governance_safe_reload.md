# M19 Version Governance And Safe Reload

## Current Scope

VersionLock, plugin/schema/adapter/mapping version facts, migration registry, generation-based reload.

## Current Status

Closed for framework scope.

## Boundary

No dangerous DLL unload or running-task replacement.

## Required Validation

Version compare, multi-version registry, cache invalidation, migration paths, generation isolation.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
