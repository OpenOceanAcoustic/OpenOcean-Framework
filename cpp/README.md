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
core/                         DataArray, Unit, Axis, DataType and domain data objects.
schema/                       ParamSpec, PinSpec, NodeSpec, PluginManifest.
blueprint/                    BlueprintGraph, NodeInstance, DataEdge, ExecEdge.
compiler/                     PinChecker, GraphCompiler, ExecutionPlan.
runtime/                      NodeContext, NodeResult, DagExecutor, control runtime.
io/                           JSON, YAML, NetCDF, HDF5 adapters.
cache/                        CacheKey, CacheStore.
provenance/                   RunSnapshot, ProvenanceRecord.
algorithms/                   Official C++ acoustic/channel/signal/estimation algorithms.
nodes/                        Built-in blueprint node wrappers.
plugin/                       Command, Python worker, Cpp host, remote runtime, versioning.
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

Algorithms may depend on `core` and selected `io` modules, but must not depend on UI, compiler, runtime control flow, or plugin registries.

