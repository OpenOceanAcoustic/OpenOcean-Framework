# PBE-1 OpenOcean Production Blueprint Engine

Date: 2026-07-12
Status: Active

## Purpose

PBE-1 is the production-closure umbrella after M00-M20. It does not create an
M21 milestone and does not rewrite the historical meaning of M00-M20. Its goal
is to turn the existing executable workflow framework into a production-grade
hybrid simulation blueprint engine that is editable, schedulable, debuggable,
observable, recoverable, certifiable, and suitable for long-running workloads.

The selected execution model is:

```text
Batch Dataflow DAG
+ Control/Event Flow
+ Discrete-event scheduling
+ Optional fixed-step clock domains
```

OpenOcean does not adopt Unreal Engine's Actor, World, rendering, physics, or
global Tick model. Acoustic algorithms also remain outside this milestone and
continue through domain plugins.

## Canonical Architecture

```text
Blueprint Project / Asset Registry
  -> BlueprintDocument + Transaction Journal
  -> GraphCompiler v2
  -> ExecutionPlan v2
  -> Runner
  -> DAG Executor + Simulation Scheduler
  -> Process Plugin / Stable ABI / Shared Artifact
  -> Cache + Checkpoint
  -> RunSnapshot + .ootrace
  -> Debugger / Report / Studio
```

The following invariants remain mandatory:

- `OpenOceanEngine` is the application facade.
- `Runner` is the only product compile/run API.
- Runtime executes an `ExecutionPlan`, never an authoring graph directly.
- `RunSnapshot` is the durable audit fact source; trace is diagnostic evidence.
- UI, FastAPI, AppHost, CLI, SDK, and plugins must not bypass the facade/Runner.
- Plugin payload and physical semantics remain plugin-owned.
- Process isolation remains the default plugin safety boundary.

## Phases

| Phase | Deliverable | Historical production closure |
| --- | --- | --- |
| PBE-00 | Governance, baseline, dual-status ledger | M00-M20 |
| PBE-01 | Structured trace foundation | M06/M10/M11/M17/M18 |
| PBE-02 | Fault injection, resource ledger, soak gate | M00/M06/M08/M09/M20 |
| PBE-03 | Project assets, transactions, Undo/Redo, recovery | M03/M05/M11 |
| PBE-04 | Discrete-event and fixed-step hybrid scheduler | M06/M12/M17 |
| PBE-05 | Function graphs, event interfaces, explicit state | M03/M04/M05/M12/M15 |
| PBE-06 | Breakpoints, stepping, watches, call stack | M06/M11/M17/M18 |
| PBE-07 | APKG static/dynamic certification | M02/M08/M09/M13/M19 |
| PBE-08 | Studio asset/debug/trace integration | M15/M17/M18 |
| PBE-09 | Release certification | M20 |

## Critical Semantics

- Simulation time uses signed 64-bit nanoseconds.
- Event ordering is `(simulation_time_ns, priority, sequence)`; lower priority
  values execute first and sequence is assigned deterministically.
- Fixed-step nodes run only in their declared clock domain; there is no global
  Tick.
- Wall time enters deterministic simulation only through a recorded real-time
  adapter.
- Stateful nodes are not cacheable unless they declare deterministic behavior,
  a state digest, and checkpoint support.
- BlueprintDocument v1 batch behavior remains compatible when v2 is introduced.
- Process worker v3 remains compatible; hybrid lifecycle support is opt-in.
- Watch expressions are schema field paths only and never inspect plugin-private
  memory or expand large artifacts.

## Implementation Discipline

Each phase is independently designed, test-driven, verified, documented, and
committed. A phase cannot be closed by file presence or unit tests alone; its
acceptance row in `ACCEPTANCE_MATRIX.md` must contain fresh command evidence.

Implementation order is fixed:

```text
PBE-00 -> PBE-01 -> PBE-02 -> PBE-03 -> PBE-04
       -> PBE-05 -> PBE-06 -> PBE-07 -> PBE-08 -> PBE-09
```

Trace precedes reliability testing so failures are observable. Asset
transactions precede language expansion. Hybrid scheduling precedes debugger
stepping semantics. Studio integration consumes backend contracts only after
those contracts are verified.

## Final Exit Gate

PBE-1 is complete only when:

- all C++, Python, and UI tests pass;
- new PBE-1 code reaches at least 95% line and 90% branch coverage;
- critical Core execution files reach at least 90% line coverage;
- Windows GCC Debug/Release and MSVC Debug pass;
- standard trace overhead is within the recorded budget;
- deterministic replay produces identical event order and semantic digests;
- nightly one-hour and release eight-hour soak gates pass;
- worker crash/hang/protocol failures do not crash or contaminate the engine;
- no active run, worker lease, shared allocation, or temporary worker directory
  remains after quiescence;
- M00-M20 production-closure evidence is complete.

Bellhop may be used as an OOB chain smoke fixture, but Bellhop physical
correctness is not a PBE-1 acceptance requirement.
