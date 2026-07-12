# PBE-06 Blueprint Debugger v1 Design

Date: 2026-07-12
Status: Implementing; functional implementation present, certification pending

## Purpose

PBE-06 adds a run-scoped, Engine-owned debugger above Runner, DAG Runtime,
SimulationRuntime and BlueprintLanguageRuntime. Debugging never mutates a
Blueprint asset and never creates a second execution path.

## Contracts

- DebugSession owns bounded breakpoints, watches, stepping state and audit facts.
- Safe boundaries are before/after node, before/after event, callable
  enter/return and language state commit/rollback.
- Continue, Step Into, Step Over and Step Event are cooperative operations.
- Call stacks expose Blueprint frames only. Process plugins remain black boxes.
- Watches resolve declared node pins or explicit language state. JSON field
  paths traverse objects only; arbitrary expressions are forbidden.
- Watch previews are capped at 4 KiB and always carry bytes, digest and
  truncation facts. Large artifacts remain descriptors.

## Product Boundary

OpenOceanEngine owns DebugController instances and exposes all control methods.
AppHost interactive commands and FastAPI endpoints only forward these methods.
Studio debugger panels and visual node highlighting belong to PBE-08.

## Audit

The `debug` Trace channel records safe boundary facts. RunSnapshot records the
debug session, final state, last pause reason, step mode, command sequence,
breakpoint hit count and bounded watch digests. Trace remains diagnostic;
RunSnapshot remains the durable execution fact source.

## Open Certification

PBE-06 remains Implementing until line/branch coverage and configured
sanitizer lanes pass. Step Out, conditional breakpoints, data breakpoints and
plugin-private debugging are intentionally outside v1.
