# M10 Cache Fingerprint

## Current Scope

Stable fingerprints, cache store, runtime cache hits, version/schema/adapter/mapping participation.

## Current Status

Closed with M19 facts.

## Boundary

Cache must not ignore plugin/schema/adapter/mapping changes.

## Required Validation

Stable keys, invalidation, corrupt entries, cache hit restoration, concurrent safety.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
