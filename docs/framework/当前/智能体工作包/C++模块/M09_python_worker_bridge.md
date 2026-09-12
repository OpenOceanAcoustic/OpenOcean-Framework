# M09 Python Worker Bridge

## Current Scope

Process-isolated Python worker, pipe contract, environment resolver, artifact refs, RunSnapshot/cache provenance.

## Current Status

Closed; future pool use is separate.

## Boundary

No embedded Python as default runtime; no kwargs as public contract.

## Required Validation

Protocol round-trip, env isolation, artifacts, timeout, malformed worker response.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
