# Current M00-M20 Roadmap

Date: 2026-06-27

当前状态基于代码仓库最新实现和已提交文档。水声核心算法不作为 M00-M20 阻塞项。

| Module | Current scope | Status |
| --- | --- | --- |
| M00 | Project scaffold, quality gates, diagnostics foundation | Closed for framework scope |
| M01 | Core data types, values, units, tensors, signal basics | Closed for framework scope |
| M02 | Schema and plugin manifest foundation | Closed with M19 version governance |
| M03 | Blueprint Graph model and JSON round-trip | Closed with edge mapping/version facts |
| M04 | Pin type system and validation | Closed for framework scope |
| M05 | GraphCompiler to ExecutionPlan | Closed with version/mapping propagation |
| M06 | DAG Runtime and RunContext | Closed with cache/snapshot integration |
| M07 | Builtin nodes and minimum connected smoke path | Closed for framework scope |
| M08 | Command Runtime process adapter | Closed; future pool integration is separate |
| M09 | Python Worker bridge over process pipes | Closed; future pool integration is separate |
| M10 | Cache fingerprint and store | Closed with version/schema/adapter/mapping facts |
| M11 | RunSnapshot provenance | Closed with version lock attributes |
| M12 | Control flow core and runtime scheduling | Closed for framework scope |
| M13 | Payload schema, ArtifactRef, adapter, contract interpreter | Closed for framework scope |
| M14 | Domain Plugin Boundary / M20+N deferred | Intentionally deferred, not Bellhop in core |
| M15 | Plugin editor metadata and SDK foundation | Closed; SDK Toolchain v1 extends it post-M20 |
| M16 | Declarative Mapping Engine | Closed; no high-risk physical conversions |
| M17 | Runner API | Closed as product API |
| M18 | CLI + RunSnapshot HTML Report | Closed; not React Flow UI |
| M19 | Version governance, schema migration, safe reload | Closed for framework scope |
| M20 | C++ E2E Regression Gate | Closed as framework gate |

## Post-M20 Infrastructure Slices

| Slice | Status | Rule |
| --- | --- | --- |
| SDK Toolchain v1 | Implemented | Not M21; supports interface_bind, generated specs, apkg, installer, generation publication. |
| Process Pool v1 | Implemented as infrastructure | Not wired into production Runtime yet; opt-in future Command/Python worker optimization. |

## Next Allowed Work

- Documentation maintenance must preserve this current roadmap.
- Process Pool production integration requires a new plan and M20 E2E regression.
- UI/React Flow integration can start after CLI/Runner/RunSnapshot paths remain stable.
- M20+N acoustic domain plugins can define concrete physical payloads when algorithms are introduced.
