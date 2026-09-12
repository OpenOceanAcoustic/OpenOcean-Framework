# M08 Command Runtime

## Current Scope

External command process execution, staging, stdout/stderr/exit handling, timeout, artifacts, provenance.

## Current Status

Closed; future pool use is separate.

## Boundary

No real acoustic wrapper by default; no bypass of Manifest/Schema/Runner.

## Required Validation

Success/failure, timeout, malformed output, output limits, snapshot/cache facts.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
