# M20 E2E Regression Gate

## Current Scope

Smoke/full E2E proving Graph->Compiler->Runner->Runtime->Cache->RunSnapshot->Report->CLI.

## Current Status

Closed as framework gate.

## Boundary

No Bellhop mock or signal synthesis requirement in framework M20.

## Required Validation

CLI validate/run/report, snapshot comparator, cache second hit, version facts, failure diagnostics.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
