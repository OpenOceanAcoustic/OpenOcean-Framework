# OpenOcean C++ First Source Layout

This directory contains the C++ first implementation skeleton for the OpenOcean blueprint workflow runtime.

## Top-Level Layout

```text
cpp/
  cmake/                      CMake helper modules and build options.
  include/openocean/          Public C++ headers.
  src/                        C++ implementation files.
  tests/                      C++ unit, integration, and e2e tests.
  tools/                      CLI and helper executables.
  plugins/                    Built-in and example C++ plugin targets.
```

## Infrastructure Modules

```text
base/                         Status, Result, ErrorCode.
diagnostics/                  Diagnostic and DiagnosticCollector.
memory/                       ObjectPool, MemoryArena, BufferPool, AlignedBuffer.
concurrency/                  BlockingQueue, ThreadPool, CancellationToken, TaskScheduler.
resource/                     ScopeGuard, TempDirectory, AtomicFileWriter, WorkDirectory.
logging/                      Logger, LogContext, LogSink.
hashing/                      HashBuilder and Fingerprint.
```

These modules must not depend on blueprint, compiler, runtime, algorithms, nodes, or plugins.

## Domain Modules

```text
core/                         Generic values, units, parameters and spatial primitives.
contracts/                    Payload, artifact, adapter and field-binding contracts.
blueprint/                    BlueprintDocument, graph, patch and language contracts.
compiler/                     GraphCompiler, program compiler and ExecutionPlan.
runtime/                      RunContext, DAG executor and language runtime.
cache/                        CacheKey, CacheStore.
provenance/                   RunSnapshot, ProvenanceRecord.
simulation/                   Deterministic event scheduling and checkpoint contracts.
nodes/                        Domain-neutral built-in control and sink nodes.
plugin/                       SDK, package, process runtime and version governance.
report/                       HTML report generation.
api/                          Runner facade and UI/API bridge.
cli/                          Command implementations.
```

## Dependency Rule

Keep dependencies one-way:

```text
base / diagnostics / memory / concurrency / resource / logging / hashing
  -> core
  -> schema
  -> blueprint
  -> compiler
  -> runtime
  -> nodes / cli / api
```

Domain algorithms belong to external plugins and depend only on the exported SDK.
They must not be compiled into Framework Core or introduce domain ordering into
the generic graph compiler.

