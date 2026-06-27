# M18 CLI And RunSnapshot HTML Report

## Current Scope

openocean_cli validate/run/report and offline HTML rendering from RunSnapshot.

## Current Status

Closed.

## Boundary

Not React Flow UI; report facts come only from RunSnapshot.

## Required Validation

CLI arguments, valid/invalid graph, snapshot write/read, HTML escaping.

## Agent Notes

- Use code facts and current tests before relying on historical plans.
- Keep public contracts validated and serializable.
- If this module touches Cache, RunSnapshot, Schema, Runner, SDK, or process runtime, add focused regression tests.
