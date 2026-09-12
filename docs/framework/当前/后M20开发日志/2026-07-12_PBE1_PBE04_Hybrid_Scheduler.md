# PBE-04 Hybrid Simulation Scheduler

Date: 2026-07-12
Status: Functionally verified; deterministic replay certified; coverage and sanitizer runtime pending

## Goal

Add deterministic discrete-event scheduling, fixed-step clock domains,
stateful checkpoint/restore, recorded external events and optional process
worker v4 without creating a second product execution path.

## Delivery Slices

1. Simulation time and BlueprintDocument/ExecutionPlan v2 contracts.
2. Deterministic bounded event scheduler and shared activation execution.
3. Fixed-step domains and controlled external event record/replay.
4. Stateful executor, `.oockpt`, RunSnapshot and Trace integration.
5. Optional process worker v4 and Engine/AppHost/FastAPI contracts.

## Verification Policy

This continuation runs Debug build, full CTest, Python tests, UI build and
format checks. LCOV is explicitly deferred by request, so implementation may be
recorded as verified while coverage certification remains open.

Implementation evidence is appended only after each gate actually passes.

## Implemented Evidence

- `BlueprintDocument` format v2 adds bounded `SimulationSpec`, time domains,
  node execution semantics, and event pins/edges. Legacy v1 documents migrate
  in memory while their original digest is verified before migration.
- `ExecutionPlan` v2 carries the simulation contract and node execution facts.
  Event cycles do not participate in the data-DAG topological sort. Scheduled
  nodes feeding batch-only nodes are rejected before Runtime.
- `DeterministicScheduler` orders by
  `(simulation_time_ns, priority, sequence)`, bounds pending/processed and
  zero-advance events, supports fixed-step domains, and exposes validated
  checkpoint restore cursors.
- `SimulationRuntime` remains a Runner-selected internal execution strategy.
  Batch initialization still uses `DAGExecutor`; event/fixed-step activations
  use the registered executor contracts and stateful factory registry. Both
  paths now share `materialize_plan_node_inputs`, so direct data bindings,
  declarative mappings and registered adapters cannot diverge by scheduler.
- Stateless activation cache identity includes Blueprint/node configuration,
  simulation time, event payload digest, all materialized input digests, plugin
  version, and resulting output contracts. Stateful nodes remain uncached unless
  a later certified policy can restore both output and state atomically.
- `.ooevents` is an atomic, versioned, hash-chained external event record. Live
  input uses a bounded control queue; accepted events receive an external
  sequence, are persisted before scheduler admission, and completion requires
  explicit input close.
- `.oockpt` persists pending events, scheduler cursor, event-log identity, and
  bounded state payloads. Resume rejects Blueprint/plan/version/state mismatch.
- RunSnapshot schema v2 adds a structured optional simulation summary containing
  state, current time, event counts, checkpoint and external-log references;
  v1 files migrate on read. Scheduler operations emit trace events.
- `process_worker.v4` adds pinned run/node lifecycle commands:
  `sim_init`, `sim_activate`, `sim_checkpoint`, `sim_restore`, and
  `sim_finalize`. v1-v3 remain batch-only in the product Engine.
- Engine, AppHost, and FastAPI expose simulation options, bounded external
  event submission, input close, and status querying without bypassing Runner.

## Verification Evidence

Executed on 2026-07-12 with Windows MSYS2 UCRT64 GCC 16.1.0:

```text
cmake --build --preset gcc-debug                         passed
ctest --preset gcc-debug --output-on-failure             93/93 passed
simulation/process targeted regression                   passed
Python 3.12: python -m pytest py/tests -q                21 passed, 1 skipped
npm --prefix ui run build                                passed
```

The targeted PBE-04 suite verifies:

- SimTime overflow and invalid enum/domain rejection.
- deterministic time/priority/sequence ordering and restore ordering;
- fixed-step horizon and resource-budget rejection;
- live event queue backpressure, durable record, close, and replay checks;
- event-log/checkpoint corruption and digest mismatch rejection;
- stateful pause/checkpoint/new-instance restore equivalence;
- stateless activation cache hit and time-based invalidation;
- Runner selection and RunSnapshot simulation facts;
- worker v4 lifecycle and stateful factory integration.
- batch data output -> scheduled-node declarative mapping through the shared
  Runtime input materializer;
- one `.ooevents` log replayed 100 times with identical activation order,
  semantic output digest, processed-event count and final simulation time.

## Open Certification Gates

- LCOV was explicitly deferred for this execution. PBE-04 cannot become
  `Verified` until new-code line coverage is at least 95% and branch coverage
  is at least 90%.
- The 100-run deterministic replay certification passed on 2026-07-12.
- Windows MSYS2 UCRT64 GCC sanitizer presets compile instrumented objects but
  cannot link because the installed GCC distribution has no `libasan` or
  `libubsan`. This is a sanitizer-toolchain blocker, not a passing gate. The
  clang-cl ASAN / WSL UBSAN release lanes remain required.
- TCP/UDP, AI inputs, domain-specific clocks, and Studio controls remain
  adapters or PBE-08 work; they are not part of this scheduler implementation.
