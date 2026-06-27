# Agent 工作参考

本文件定义 AI Agent 在本仓库处理 OpenOcean 文档和执行任务时的默认读取顺序、目录语义和修改边界。

## Agent skills

### Issue tracker

Issues、PRD 和可执行任务默认进入 GitHub Issues。详见 `docs/agents/issue-tracker.md`。

### Triage labels

使用默认五态 triage 标签词汇：`needs-triage`、`needs-info`、`ready-for-agent`、`ready-for-human`、`wontfix`。详见 `docs/agents/triage-labels.md`。

### Domain docs

本仓库是 OpenOcean 的单一文档事实源；实现代码仓库为 `E:\phD_sysu\Framework\OpenOcean-Framework`。详见 `docs/agents/domain.md`。

## 先读顺序

1. [README.md](README.md)：确认文档地图和当前目录职责。
2. [当前/里程碑状态/2026-06-17_M01-M05_契约骨架与可编译工作流里程碑状态.md](当前/里程碑状态/2026-06-17_M01-M05_契约骨架与可编译工作流里程碑状态.md)：确认当前契约骨架里程碑定位和退出标准。
3. [当前/里程碑状态/2026-06-17_M00_D0.5_基础设施底座里程碑状态.md](当前/里程碑状态/2026-06-17_M00_D0.5_基础设施底座里程碑状态.md)：需要回看 M00/D0.5 遗留项时阅读。
4. [当前/智能体工作包/C++模块/README.md](当前/智能体工作包/C++模块/README.md)：确认 M00-M20 模块主线、依赖顺序和 agent 执行协议。
5. [评审/2026-06-17_被动声纳方程工作流系统架构审计/README.md](评审/2026-06-17_被动声纳方程工作流系统架构审计/README.md)：涉及 SL/TL/NL/Receiver/Signal Processing/Environment/AI provider 时必须阅读。
6. [执行计划/2026-06-17_被动声纳方程数据契约重整计划/README.md](执行计划/2026-06-17_被动声纳方程数据契约重整计划/README.md)：确认声纳方程节点契约解释与校验队列。
7. [执行计划/2026-06-15_评审后执行计划/README.md](执行计划/2026-06-15_评审后执行计划/README.md)：确认历史优先级、执行队列、风险和人工评审门禁。
8. [评审/2026-06-15_产品架构评审/README.md](评审/2026-06-15_产品架构评审/README.md)：需要理解产品和架构评审背景时阅读。

## 目录语义

| 路径 | Agent 应如何使用 |
| --- | --- |
| `当前/` | 当前事实源。优先从这里读取当前有效资料。 |
| `当前/里程碑状态/` | 各里程碑节点的完成度、遗留项和依赖关系。 |
| `当前/智能体工作包/C++模块/` | 当前 C++ First 模块工作包。执行具体模块任务时以这里为准。 |
| `执行计划/` | 当前和历史执行计划。用于判断优先级、任务队列和风险。 |
| `评审/` | 日期评审结果。用于理解为何这么排优先级。 |
| `代码评审/` | 代码或文档评审输出。用于修复前后对照。 |
| `归档/` | 历史快照。默认只读，除非任务明确要求整理归档。 |
| `网页/` | 人类阅读入口。保留 HTML 页面；修改 Markdown 后如影响人类阅读，应同步更新对应 HTML。 |
| `docs/agents/` | Agent 工程技能配置。只记录 issue tracker、triage 标签和领域文档读取规则。 |

## 当前主线判断

当前工程主线是：

```text
C++ First 基础设施
-> Schema / PinType / Plugin Manifest
-> Blueprint Graph / Graph Compiler
-> DAG Runtime / Cache / RunSnapshot
-> Plugin SDK 最小闭环
-> Node Contract Interpreter / Validator
-> 异构模型与算法的能力协商
```

如果任务没有特别说明，优先按 `当前/智能体工作包/C++模块/README.md` 的 M00-M20 顺序推进。

## Agent 执行约束

- 开始任务前，先确认目标模块的上游依赖是否已经存在或已定义。
- 只修改目标模块文档声明的范围；跨模块修改必须说明原因。
- 对 Schema、ABI、缓存、RunSnapshot、执行计划有影响的改动，必须补充评审点或测试要求。
- 归档目录默认不可作为当前需求来源，只能作为历史对照。
- 评审结论和执行计划冲突时，以最新日期的执行计划为准，并在输出中说明冲突。
- Markdown 面向 agent 执行，HTML 面向人类阅读；不要因为整理 Markdown 而删除 HTML。
- 文档仓库给出计划和验收标准；实现仓库给出代码真实状态。两者冲突时必须说明冲突，并优先用最新日期的执行计划修正文档状态。

## 输出格式建议

Agent 完成任务后，应输出：

1. 变更摘要。
2. 修改文件。
3. 验证结果。
4. 未覆盖风险。
5. 需要人工评审的问题。

## Defensive Programming Gate

Milestone implementation and planning work must follow
`执行计划/2026-06-18_防御性编程开发过程约束/README.md`.

When updating work packages or execution plans, preserve these requirements:

- Public contracts must define required fields, stable IDs, version behavior,
  error paths, and round-trip expectations.
- Agents must require negative tests for malformed input, missing fields,
  dangling references, duplicate IDs, and diagnostic precision.
- UI, SDK, Python, Runtime, Cache, and Compiler paths must not bypass canonical
  contracts with arbitrary JSON, kwargs, or giant ParameterSet payloads.
- Completion reports must state which defensive checks, negative tests, and
  validation gates were performed.

## Coverage And Test Completeness Gate

Milestone plans and completion reports must distinguish feature coverage from
line coverage.

- Feature coverage targets are accepted only when backed by an explicit feature
  matrix. A milestone slice marked 95% feature-complete must cover at least 95%
  of that matrix or list the missing items as unfinished.
- Test completeness means all tests in the declared gate pass 100%. Do not use
  "100% tests" to mean every possible behavior has been tested.
- Line coverage percentages require an actual coverage artifact, such as
  lcov/gcov/genhtml or another named tool output. If no artifact was generated,
  reports must say so and must not claim numeric line coverage.
- Cache, Runtime, Compiler, Schema, Plugin, SDK, Python Worker, and UI changes
  must include happy-path, negative, round-trip, and diagnostic tests for every
  public behavior they add or change.

## Passive Sonar Equation Spine

OpenOcean documentation and agent work must treat the passive sonar equation as
the durable domain spine. Keep SDK, CLI, Python Worker, Blueprint Graph, DAG
Runtime, Cache, and RunSnapshot, but describe them as adapters and execution
layers around interpretable node contracts.

The default workflow chain is:

```text
Source / SL
  -> Environment
  -> Propagation / TL
  -> Noise + Reverberation / NL + RL
  -> Receiver + Array + Directivity / DI
  -> Signal Synthesis
  -> Signal Processing / Detection / Classification / Inversion
  -> Result Stream / Artifact / Visualization
```

Agent-facing interpretation:

- `SL` is Source Level, not only transmitter. Source covers passive targets,
  ship-radiated signals, pulse/CW sources, measured replay, communication
  sources, and active transmitters.
- `TL` is a capability-bearing propagation product, not one fixed acoustic
  model. Ray models, normal modes, wavenumber integration, PE, and AI providers
  expose different products; synthesis must branch by declared capability.
- Do not force all acoustic model outputs into one universal physical data
  object. M13 is a Node Contract Interpreter / Validator first: model nodes
  declare `DataProductDescriptor`, algorithm nodes declare
  `InputRequirementDescriptor`, and Compiler/Runner decide direct match,
  adapter suggestion, lossy conversion, or structured refusal.
- Environment is first-class: dynamic sea surface, current, 3D T/S/D data,
  sound-speed fields, bathymetry/terrain, seabed model, boundary condition,
  time variation, uncertainty, and AI inversion provenance.
- Receiver is the physical platform, array, sensor, pose, motion, calibration,
  and receive directivity layer. `DT` belongs to detection threshold and
  downstream processing, not to the receiver module name.
- Noise and reverberation are independent NL/RL contracts. Do not hide them as
  generic propagation fields.
- Offline files, TCP/UDP streams, replay, generated simulation, and AI outputs
  must enter through declared input modes, adapters, providers, and schema
  contracts.
- `ParameterSet`, metadata maps, kwargs, and arbitrary JSON are extension bags
  only. They must not replace SL/TL/NL/Receiver/Synthesis/Processing contracts.

When writing or updating M00-M20 plans, reports, or work packages, state which
sonar-equation roles are affected and whether units, coordinates, sampling,
capabilities, diagnostics, cache fingerprints, and snapshot provenance remain
auditable.

## Payload Schema And Adapter Module Rule

Plugin authors define their own payload schemas for algorithm-specific inputs
and outputs. The plugin editor or SDK may generate typed payload interfaces,
validators, serializers, UI forms, C++ stubs, Python Pydantic models, and test
fixtures from those schemas. Core must not guess or globally standardize every
physical field used by Bellhop, RAM, Kraken, PE, AI providers, waveguide
invariant workflows, Green function workflows, or other niche algorithms.

Runtime-visible payloads must cross node boundaries through `ArtifactRef`
and schema identifiers. Large or private payload contents may be JSON, HDF5,
NPY, MAT, binary, vendor formats, or AI tensor artifacts, but the framework
must at least track schema id/version, media type, URI, digest, size, producer,
plugin version, cache participation, and RunSnapshot provenance.

Connections between plugins should be resolved in this order:

```text
Direct field binding
  -> Declarative mapping
  -> Registered adapter module
  -> Custom adapter module
  -> Structured refusal
```

Field values may come from upstream artifact fields, UI fixed values, graph
parameters, runtime context, or adapter output. Binding and mapping choices
must be compiled into ExecutionPlan, included in cache keys where relevant,
and recorded in RunSnapshot.

Adapters are first-class modules, not hidden code paths. Official, community,
and vendor adapters must use the same `AdapterManifest`, registry, validation,
execution, cache, diagnostic, and RunSnapshot rules. Core must not contain
special-case physical conversion branches such as `if plugin == bellhop`.

## Process Isolation And Pooling Rule

Process-level plugins are the preferred safety boundary for untrusted,
experimental, Python, MATLAB, AI, and external-model code. Do not replace that
boundary with in-process DLL loading, embedded Python, pybind-only execution, or
runtime DLL unload.

`openocean::process::ProcessPoolManager` is an M08/M09 infrastructure backfill
for opt-in persistent workers. It is a performance optimization inside the
process boundary, not a second runtime path. Future Command Runtime, Python
Worker, SDK-installed plugin, or model-provider integration must still enter
through Manifest, Schema, PinType, Adapter, Runner, VersionLock, Cache, and
RunSnapshot.

Pooling must remain generation-aware and defensive:

- Pool keys must include plugin version, ABI version, manifest node id,
  executable identity, cache identity, protocol version, environment
  fingerprint, and M19 generation.
- Worker communication uses the explicit `openocean.process_worker.v1` NDJSON
  stdio protocol.
- A timeout, request id mismatch, bad JSON, output overflow, reset failure, or
  health failure must destroy the worker and prevent reuse.
- A one-shot process path must remain available as the safest fallback.
- Do not connect the pool to production Runtime paths without a dedicated
  execution plan, focused negative tests, and M20 E2E regression coverage.

## UE5 Blueprint-Style Workflow Intent

OpenOcean should be built toward a UE5 Blueprint-style low-code graph system:
users compose, save, share, replay, debug, and inspect underwater-acoustics
workflows as typed visual graphs. ComfyUI-like dataflow is a useful subset, but
the durable product target is broader: typed pins, data flow, execution flow,
events, control nodes, subgraphs, exposed parameters, graph debugging, and
runtime provenance.

Keep this chain durable:

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> DAG Runtime
  -> ExecutionEvent / Cache / RunSnapshot
```

UI, CLI, SDK, Python Worker, command plugins, AI providers, offline files, and
real-time streams are adapters into that chain. They must not directly feed
Runtime with UI-private state, arbitrary JSON, kwargs, or giant ParameterSet
payloads. Every executable node must remain traceable through Manifest, Schema,
PinType, Capability, Adapter, provenance, diagnostics, cache keys, and snapshots.

Milestones should still land this incrementally: M06 may execute a DAG-first
ExecutionPlan slice, but its interfaces must leave room for UE5 Blueprint-like
execution pins, events, control flow, breakpoints, node state, and subgraph
execution in later milestones.
