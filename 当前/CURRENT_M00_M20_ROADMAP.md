# Current M00-M20 Roadmap

Date: 2026-06-27

当前状态基于代码仓库最新实现、测试结构和提交历史。水声核心算法不作为 M00-M20 阻塞项。

## Summary

M00-M20 的职责已经从“水声算法全集”固化为“通用蓝图式仿真框架基础设施”。框架已经具备从图到运行、缓存、快照、报告、版本治理、SDK 和 E2E 回归的基础闭环。

```text
Graph -> Compiler -> Plan -> Runner -> Runtime -> Cache -> Snapshot -> Report
```

这里的 `Closed` 是历史 `Baseline Closed`，表示对应基础能力已经进入框架闭环，
不等于生产级成熟度已经完成。2026-07-12 起由
[`PBE-1 Production Blueprint Engine`](宏大里程碑/PBE-1_Production_Blueprint_Engine/README.md)
单独追踪 `Production Closure`。历史状态不回写；只有 PBE-1 全部门禁通过后，
相关模块才可标记为 `Production Closed`。

## Milestone Status

| Module | Current scope | Code facts | Status |
| --- | --- | --- | --- |
| M00 | Project scaffold, build presets, quality gates | CMake presets, options, warnings, tests, third-party layout | Closed |
| M01 | Core data types | value/unit/tensor/parameter base types; domain signal/acoustics objects removed | Closed |
| M02 | Schema and plugin manifest | `schema::*`, `plugin::PluginManifest`, YAML authoring | Closed with M19 version facts |
| M03 | Blueprint Graph | `blueprint::Graph`, node/pin/edge/subgraph JSON round-trip | Closed |
| M04 | Pin type system | `types::PinType`, registry, conversion rules | Closed |
| M05 | GraphCompiler | `compiler::GraphCompiler`, `ExecutionPlan`, connection diagnostics | Closed |
| M06 | DAG Runtime | `runtime::DAGExecutor`, `RunContext`, scheduler, events | Closed |
| M07 | Builtin nodes and smoke path | builtin nodes and minimum connected tests | Closed |
| M08 | Command Runtime | process command contract and artifact bridge | Closed; future pool integration separate |
| M09 | Python Worker bridge | pipe-based Python worker and provenance sync | Closed; future pool integration separate |
| M10 | Cache | cache key, fingerprint, cache store, runtime cache events | Closed |
| M11 | RunSnapshot | snapshot model, writer, diagnostics/cache/provenance | Closed |
| M12 | Control flow | foreach/if/while/subworkflow control contracts | Closed |
| M13 | Payload/Adapter | payload schema, ArtifactRef, adapter contracts, compiler integration | Closed |
| M14 | Domain Plugin Boundary | old Bellhop-in-core direction replaced by plugin boundary | Closed as boundary / M20+N deferred |
| M15 | Plugin editor metadata / artifact descriptors | editor exporter, runtime artifact descriptor, Python/Command bridges | Closed |
| M16 | Declarative Mapping Engine | edge `field_bindings`, runtime mapping interpreter, snapshot/cache provenance | Closed |
| M17 | Runner API | `api::Runner` compile/run product API | Closed |
| M18 | CLI + RunSnapshot HTML Report | `openocean_cli` validate/run/report, `HtmlReportBuilder` | Closed |
| M19 | Version Governance + Safe Reload | version contract, VersionLock, migration registry, generation hot reload | Closed |
| M20 | C++ E2E Regression Gate | M20 E2E regression test over product chain | Closed as framework gate |

## Post-M20 Infrastructure Slices

| Slice | Code facts | Status | Rule |
| --- | --- | --- | --- |
| SDK Toolchain v1 | `plugin::InterfaceBindBuilder`, generated files, `.apkg`, installer | Implemented | Not M21; plugin development path. |
| Process Pool v1 | `process::ProcessPoolManager`, `process::ProtocolWorkerRuntime`, worker lease, NDJSON stdio protocol | Implemented with protocol-worker runtime facade | Command/Python one-shot pooling remains future opt-in work. |

## Current Boundaries

- M14 is not Bellhop wrapper. M14 is now the boundary that keeps domain algorithms out of Core until M20+N.
- M18 is not React Flow integration. M18 is CLI + RunSnapshot HTML report.
- M20 is not an acoustic algorithm acceptance gate. M20 is C++ E2E Regression Gate.
- SDK and ProcessPool are not M21. They are post-M20 infrastructure closure slices.

## Next Allowed Work

Allowed without changing this roadmap:

- PBE-1 production closure in the fixed phase order recorded by the umbrella milestone.
- ProcessPool production integration into CommandRuntime/PythonWorker, through the protocol worker facade, with M20 E2E coverage.
- UI/React Flow integration on top of Runner/Compiler dry-run/RunSnapshot.
- SDK polish: richer stub generation, installer UX, registry inspection.
- M20+N acoustic domain plugins with explicit plugin-owned payload schema and adapters.

Not allowed without new design audit:

- Core-level unified acoustic physical payload.
- CLI/UI direct runtime path that bypasses Runner.
- Reports generated from temporary logs instead of RunSnapshot.
- Automatic physical unit conversion in declarative mapping.
- Replacing the selected discrete-event plus fixed-step model with a global Tick/Actor/World model.
