# Framework Canonical Design

> 2026-09-13 单仓迁移：当前开发入口为
> [OpenOcean-Framework](https://github.com/OpenOceanAcoustic/OpenOcean-Framework)。
> Core、Service、Studio、Distribution、Docs 已合并；插件和算法仓继续独立。
> 当前目录与验收边界见 [单仓迁移说明](MONOREPO_MIGRATION.md)。

Date: 2026-06-27

OpenOcean 当前主线是通用 UE5 Blueprint-like 仿真框架。它不是把某一个水声模型硬编码进 Core，而是提供可保存、可编译、可运行、可缓存、可审计、可报告、可扩展插件的图执行系统。

## Product Thesis

目标是让用户像搭建蓝图一样搭建仿真工作流：

- 节点表达算法、数据源、适配器、控制流、报告或输出。
- Pin 和 schema 约束连接。
- Graph 是用户表达层。
- ExecutionPlan 是 runtime 执行层。
- Runner 是产品 API。
- RunSnapshot 是运行事实源。
- SDK 让插件作者声明接口并打包分发。
- 进程级运行时为不可信插件提供默认安全边界。

## Canonical Chain

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> Runner
  -> DAG Runtime
  -> Cache
  -> RunSnapshot
  -> CLI / HTML Report / E2E Gate
```

Runtime 不直接执行 Graph。CLI/UI/SDK 不绕过 Runner。报告不读取临时日志。

## Layered Architecture

| Layer | Code facts | Responsibility |
| --- | --- | --- |
| Authoring | `blueprint::Graph`, `plugin::EditorPluginSpec`, YAML authoring | 图、节点、字段、编辑器元信息。 |
| Contracts | `schema::*`, `contracts::*`, `types::*` | schema、pin type、payload、adapter、mapping。 |
| Compile | `compiler::GraphCompiler`, `compiler::ExecutionPlan` | 静态校验、连接解析、plan 生成。 |
| Product API | `api::Runner` | 编译和运行的唯一产品 API。 |
| Runtime | `runtime::DAGExecutor`, `runtime::RunContext` | DAG 调度、executor、cache、event、payload。 |
| Provenance | `provenance::RunSnapshot`, `report::HtmlReportBuilder` | 可复现事实、诊断、缓存、HTML 报告。 |
| Governance | `versioning::*`, `schema::MigrationRegistry`, `plugin::HotReloadManager` | 多版本、schema migration、generation safe reload。 |
| SDK | `plugin::InterfaceBindBuilder`, `.apkg`, installer | 插件声明、生成、打包、安装。 |
| Process Runtime | `command::*`, `python::*`, `process::*` | 进程级插件执行和未来池化优化。 |

## Domain Boundary

Core 不再提供 Framework-owned signal/acoustics 领域对象。跨进程数据统一通过插件 schema、Stable ABI、ArtifactDescriptor 与显式 adapter 表达；水声物理类型、校验和算法契约必须由 SDK/OOB 插件提供，不进入 Framework Core。

水声域进入 M20+N：

- Source/SL：发射机、姿态、位置、运动、信号形式。
- Environment：海面、海流、温盐深、地形、AI 反演环境。
- Propagation/TL：声场模型、冲激响应、到达结构、声压、振速。
- Noise/Reverberation/NL：噪声场、混响。
- Receiver/DT：接收阵、姿态、运动、接收端声学数据生成。
- Signal Processing：DOA、波束形成、匹配场、AI 处理、可视化。

这些能力通过插件 payload、adapter、capability descriptor 和 SDK 接入，而不是让 Core 猜全部物理字段。

## Payload Philosophy

插件作者定义 payload。框架负责：

- payload schema id/version。
- 字段可序列化性和基本校验。
- adapter manifest 和连接策略。
- mapping provenance。
- cache fingerprint。
- RunSnapshot 事实记录。
- migration 失败诊断。

框架不负责：

- 自动推断传播损失、波导不变量、格林函数等物理语义。
- 自动物理单位换算。
- 自动把不同算法的专属字段强行归一。

## Mapping Philosophy

M16 declarative mapping 只服务低风险字段整理：

```text
rename
select
default_value
scale
offset
```

以下操作暂缓或交给 adapter，不在 Core 自动执行：

```text
unit_convert
slice
reshape
merge
split
```

原因：这些操作可能隐含物理假设、维度语义或数据形状解释，Core 不应无审计执行。

## SDK Philosophy

SDK 是插件开发体验，不是新主线里程碑编号。

开发者路径：

```text
interface_bind
  -> EditorPluginSpec
  -> manifest / payload schema / node metadata
  -> generated stubs
  -> .apkg directory package
  -> installer
  -> registry generation
  -> Runner / RunSnapshot
```

v1 采用显式字段声明，不幻想 C++ 自动反射。Python 当前生成 Pydantic stub，不承诺完整 Python runtime package。

## Process Safety Philosophy

插件默认进程级隔离。ProcessPool 是性能优化，不是安全边界替代物。

原则：

- one-shot process 保留为安全兜底。
- pool worker 串行处理 request，并发靠多个 worker。
- 超时、协议错误、request id mismatch、输出超限、reset/health 失败都销毁 worker。
- generation 改变后新任务使用新 generation，已运行任务不被替换。
- 不做危险 DLL unload。

## Invariants

- Graph 是用户表达层，ExecutionPlan 是执行层。
- Runner 是产品 API。
- RunSnapshot 是报告事实源。
- Adapter 是一等模块。
- Cache key 必须纳入 schema、adapter、mapping、plugin/version、generation。
- YAML 只做 authoring/config，不做 runtime payload 真相。
- 历史归档只读，不作为当前路线图。
