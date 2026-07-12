# PBE-04 Hybrid Simulation Scheduler Design

Date: 2026-07-12
Status: Implementing

## Purpose

PBE-04 extends the existing one-shot dataflow DAG into a hybrid simulation
runtime while preserving the canonical product path:

```text
BlueprintDocument v2 -> GraphCompiler -> ExecutionPlan v2 -> Runner
-> DAGExecutor or SimulationScheduler -> RunSnapshot / .ootrace
```

Batch graphs remain compatible. Only documents with enabled simulation
semantics enter the scheduler.

## Fixed Semantics

- Simulation time is non-negative signed 64-bit nanoseconds.
- Event ordering is `(simulation_time_ns, priority, sequence)`; lower priority
  values run first and sequence is assigned by the scheduler.
- Fixed-step domains require an explicit end time or maximum step count.
- There is no global Tick. A node runs only when its event or clock domain
  activates it.
- Late external events are rejected, never silently clamped.
- External events are persisted before queue admission and replay their recorded
  sequence.
- Pause completes the current activation and writes an independent `.oockpt`.
- RunSnapshot is the durable audit fact; checkpoint is the recovery payload.

## Authoring And Plan Contracts

BlueprintDocument v2 adds `SimulationSpec`, time domains and node execution
specifications. Pins and edges add the `event` kind. Version 1 documents are
migrated to v2 with simulation disabled, preserving batch behavior.

ExecutionPlan v2 records execution mode, time-domain identity, deterministic
and stateful declarations, event routes and simulation limits. Dynamic output
cannot feed a batch-only consumer. Stateful nodes are non-cacheable unless they
declare determinism, state digest and checkpoint support.

## Runtime Contracts

`SimulationScheduler` owns the event queue, simulation clock, deterministic
sequence, clock cursors and external-event cursor. Independent stateless
activations may execute concurrently, but their buffered results are committed
in scheduler order. Activations of one stateful node are serialized.

`StatefulExecutorFactoryRegistry` creates one executor instance per run and
node. Instances expose activate, state digest, checkpoint, restore and finalize.
Process Worker v4 provides optional equivalent lifecycle commands. Workers
using v1-v3 remain valid batch executors and cannot claim simulation state.

## Durable Formats

- `.ooevents`: versioned append log containing Stable ABI envelope or artifact
  references, record digests and accepted scheduler sequence.
- `.oockpt`: atomically published scheduler state, pending events, clock
  cursors, external-event position and state artifact references.
- RunSnapshot v2: structured simulation summary plus event-log/checkpoint path
  and digest; v1 remains readable.

Large payloads and state are never embedded in BlueprintDocument, RunSnapshot
or event-log control records.

## Safety Boundaries

- Queue, event count, zero-time activations, checkpoint size and external input
  are bounded.
- Timestamp arithmetic, sequence overflow, malformed logs and incompatible
  restore facts fail structurally.
- Wall time is only mapped through a recorded RealTimeAdapter and never decides
  replay ordering.
- TCP/UDP receivers, function graphs, debugger stepping, Studio panels and
  acoustic physics remain outside PBE-04.

## Exit Gate

- Legacy batch regressions pass unchanged.
- Fixed-step, external-event, stateful and pause/resume paths are auditable.
- One document, version lock and event log replay 100 times with identical
  event order and semantic digests.
- Worker failure leaves no active lease, shared allocation or temporary worker
  directory.
- C++, Python and UI gates pass. LCOV is deferred for the current execution and
  must be measured before the phase is finally marked Verified.
