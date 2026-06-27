# M14 Domain Plugin Boundary

## Current Scope

Boundary marker that moves Bellhop and other acoustic algorithms to M20+N domain plugins.

## Current Status

Intentionally deferred.

## Boundary

Do not implement Bellhop wrapper in core M00-M20.

## Required Validation

Only documentation/roadmap checks until domain plugin work starts.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
