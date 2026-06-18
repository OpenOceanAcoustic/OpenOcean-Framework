# OpenOcean 2026-06-18 M01 收口与 M02-M05 契约骨架实施方案

日期：2026-06-18  
时区：Asia/Shanghai  
视角：资深架构工程师  
输入范围：文档仓库当前事实源、执行计划、评审材料、实现仓库最近 git 记录与 C++ 代码结构  
目标：把已经落地的 M01 代码事实纳入文档计划，并给出 M02-M05 的下一步可执行实施顺序。

## 1. 最新状态判断

### 1.1 Git 记录

实现仓库 `OpenOcean-Framework` 最新主线显示：

```text
387ca23 M00/M01 fix: stabilize infrastructure contracts and tests
19ae1c0 M01 feat: 被动声纳方程数据契约重整 — 20 新类型 + P0 审计修复 + 测试全覆盖
cceeea3 M01 feat: Core Datatypes 架构重构
803e116 M00 fix: 第三轮审计修复
```

文档仓库 `OpenOcean-Framework-docs` 最新主线显示：

```text
17b8ad3 20260617-对里程碑节点1进行第1次评审
0688a60 20260617-重新对功能需求进行梳理和审计
2610a0d 20260617-开始里程碑节点1，开始做数据契约
7288dc4 20260617-完成里程碑节点0，基础设施底座
```

结论：本次同步前，文档中的 `M01-M05` 里程碑状态仍把 M01 写作“未启动”，但实现仓库已经进入 `M00/M01` 收口状态。下一步不能按“从零开始 M01”推进，应先把 M01 作为已实现候选进行验收，然后启动 M02。

### 1.2 代码事实

实现仓库已经存在：

- M00 基础设施：`base`、`diagnostics`、`hashing`、`cache`、`concurrency`、`memory`、`resource`、`runtime`。
- M01 Core Datatypes：`core::Value`、`core::Unit`、`core::Quantity`、`core::Tensor`、`core::ParameterSet`。
- 声纳方程主链路对象：`SourceState`、`EnvironmentState`、`PropagationProduct`、`ReceiverState`、`SignalFrame`、`ProcessingResult`。
- 内建领域枚举：`core::DomainRole`、`core::Capability`、`core::SignalDomain` 和 `BuiltinRegistry`。
- 对应单元测试覆盖 M00/M01 主要模块。

实现仓库尚未存在：

- `schema` / `plugin` 命名空间。
- `blueprint` 命名空间。
- `types` 或 PinType 模块。
- `compiler` 命名空间。
- M01-M05 compile-only 集成测试。

## 2. 架构判断

当前最重要的设计原则是：**M02-M05 必须复用 M01 已有的领域枚举和强类型主契约，不再平行发明第二套 DomainRole、Capability 或 SignalDomain。**

后续模块的接口应围绕以下深模块形成：

| 模块 | 稳定接口 | 实现应隐藏的复杂度 | 主要收益 |
| --- | --- | --- | --- |
| M02 Schema / Manifest | Schema、Field、PluginManifest、NodeManifest、Registry、Validator | JSON 字段路径、版本兼容、能力声明、物理假设校验 | 让插件声明可发现、可校验、可生成 UI 节点库 |
| M03 Blueprint Graph | Graph、Node、Pin、Edge、GraphSerializer | ID 唯一性、悬空边、子图、UI metadata round-trip | 让用户表达层和 Runtime 解耦 |
| M04 Pin Type System | PinType、TypeRegistry、TypeRelation、TypeCheckResult | 单位、坐标、信号域、传播能力、隐式/显式转换规则 | 在编译前拒绝错误链路 |
| M05 Graph Compiler | GraphCompiler、CompileResult、ExecutionPlan | 结构校验、类型校验、能力校验、拓扑排序、可定位诊断 | 让 Runtime/Cache/RunSnapshot 有稳定输入 |

不要直接推进 M06 Runtime。Runtime 现在已有原型，但还缺少 M02-M05 的稳定输入；继续扩 Runtime 会把工作流契约、类型校验和执行语义混在一起，降低 locality。

## 3. 下一步总路线

推荐路线：

```text
S0 文档状态追平 + M01 验收
  -> S1 M02 Schema / Plugin Manifest
  -> S2 M03 Blueprint Graph
  -> S3 M04 Pin Type System
  -> S4 M05 Graph Compiler
  -> S5 M01-M05 Compile-only Workflow Gate
```

退出目标：

```text
ManualSource.source
  -> StaticEnvironment.environment
  -> RayPropagationMock.propagation_product(arrivals, impulse_response)
  -> AmbientNoiseMock.noise_field
  -> TowedArrayReceiver.receiver
  -> TimeDomainSynthesizer.array_timeseries
  -> Beamformer.doa_estimate
  -> ReportSink.artifact
```

正向链路必须能生成 `ExecutionPlan v0`。负向链路必须被 Compiler 拒绝，并输出包含 `node_id`、`pin_id`、`required_capability`、`provided_capability`、`suggestion` 的诊断。

## 4. S0：文档状态追平与 M01 验收

目标：把“文档计划”与“代码事实”对齐，避免后续 agent 重复实现 M01。

任务：

1. 持续保持 `当前/里程碑状态/2026-06-17_M01-M05_契约骨架与可编译工作流里程碑状态.md` 与实现仓库同步；本次已将 M01 状态从“未启动”修正为“实现候选，待验收”。
2. 对照 `M01_cpp_core_datatypes.md` 检查实现是否覆盖必需主契约。
3. 重点复核 `core::Capability`、`PropagationProduct`、`ParameterSet` 的职责边界，确保 ParameterSet 仍只是扩展域。
4. 跑根目录质量门禁，记录 configure/build/test 结果。

验收：

- M01 不再被计划系统视为未启动。
- M01 仍有缺口时，形成明确补丁清单，而不是阻塞 M02 全部工作。
- 质量门禁失败时先修阻塞项，再开 M02。

## 5. S1：M02 Schema / Plugin Manifest

目标：建立节点和插件声明契约，让节点库可发现、可校验、可版本治理。

建议文件范围：

```text
cpp/include/openocean/schema/schema.hpp
cpp/include/openocean/schema/field.hpp
cpp/include/openocean/schema/validator.hpp
cpp/include/openocean/schema/registry.hpp
cpp/include/openocean/plugin/manifest.hpp
cpp/include/openocean/plugin/node_manifest.hpp
cpp/src/schema/*.cpp
cpp/src/plugin/*.cpp
cpp/tests/unit/schema/*.cpp
cpp/tests/unit/plugin/*.cpp
examples/manifests/sonar_mock_manifest.json
```

关键约束：

- `PluginManifest` 引用 M01 的 `core::DomainRole`、`core::Capability`、`core::SignalDomain`。
- `Schema` 描述字段、类型、必填、默认值、单位和字段路径。
- `Manifest` 描述插件包、ABI、版本、节点、能力、运行时依赖、输入模式和物理假设。
- `SchemaValidator` 输出 `diagnostics::Diagnostic`，不得只返回 bool。
- 暂不做动态插件加载，只做声明解析、校验和注册。

测试：

- 合法 manifest 解析和注册。
- 缺字段、未知 role、未知 capability、版本不兼容。
- 字段路径诊断。
- mock manifest round-trip。

人工评审点：

- Schema 与 Manifest 是否分离。
- Capability 是否复用 M01，不出现第二套能力词表。
- Manifest 是否足够表达射线、简正波、PE、AI provider 的物理假设。

## 6. S2：M03 Blueprint Graph

目标：建立用户表达层，支持保存、加载、编辑工作流，但不执行。

建议文件范围：

```text
cpp/include/openocean/blueprint/graph.hpp
cpp/include/openocean/blueprint/node.hpp
cpp/include/openocean/blueprint/pin.hpp
cpp/include/openocean/blueprint/edge.hpp
cpp/include/openocean/blueprint/serializer.hpp
cpp/src/blueprint/*.cpp
cpp/tests/unit/blueprint/*.cpp
examples/workflows/sonar_mock_workflow.json
```

关键约束：

- Graph 是用户表达层，只保存 node、pin、edge、subgraph、UI metadata。
- Runtime 不直接执行 Graph。
- Pin 引用 Manifest/Schema 提供的节点声明和 M04 的 PinType 描述。
- GraphSerializer 必须 round-trip 保留 UI 坐标、注释和 metadata。

测试：

- 节点、pin、edge 增删。
- 重复 ID 和悬空边诊断。
- data edge 与 exec edge 区分。
- 最小声纳方程 mock workflow round-trip。

人工评审点：

- Graph 是否混入 Runtime 状态。
- UI metadata 是否污染执行契约。

## 7. S3：M04 Pin Type System

目标：在编译前发现声纳方程链路的类型、单位、能力和信号域错误。

建议文件范围：

```text
cpp/include/openocean/types/pin_type.hpp
cpp/include/openocean/types/type_registry.hpp
cpp/include/openocean/types/type_relation.hpp
cpp/include/openocean/types/conversion_rule.hpp
cpp/src/types/*.cpp
cpp/tests/unit/types/*.cpp
```

关键约束：

- PinType 是领域类型，不是 C++ 类型别名。
- 必须表达 `DomainRole`、`Capability`、`SignalDomain`、单位、坐标系、相干性和采样约束。
- 简单安全转换可以隐式；复杂转换必须要求显式转换节点。
- TypeCheckResult 必须带可给 UI 展示的 suggestion。

测试：

- 同类型连接通过。
- `pressure_field` 不能连接到要求 `impulse_response` 的合成节点。
- TLField only 不能进入相干波形合成。
- 坐标系、单位、采样率不匹配时输出定位诊断。

人工评审点：

- 类型系统是否过宽，导致错误连接漏检。
- 类型系统是否过窄，导致合理模型无法组合。

## 8. S4：M05 Graph Compiler

目标：将 Blueprint Graph 编译为 `ExecutionPlan v0`，作为 M06/M10/M11 的稳定输入。

建议文件范围：

```text
cpp/include/openocean/compiler/graph_compiler.hpp
cpp/include/openocean/compiler/compile_result.hpp
cpp/include/openocean/compiler/execution_plan.hpp
cpp/include/openocean/compiler/plan_node.hpp
cpp/include/openocean/compiler/plan_edge.hpp
cpp/src/compiler/*.cpp
cpp/tests/unit/compiler/*.cpp
cpp/tests/integration/test_compile_only_sonar_workflow.cpp
```

关键约束：

- Compiler 不执行插件算法。
- Compiler 只做静态校验、拓扑整理和计划生成。
- ExecutionPlan 必须保留 plugin version、schema version、capability、physical assumption、cache fingerprint input、provenance input。
- 所有错误必须能定位到 node、pin 或 field_path。

测试：

- 正向 mock workflow 编译成功。
- 缺输入、类型错误、单位错误、能力缺失、数据环失败。
- ExecutionPlan JSON round-trip 稳定。
- Diagnostic 可被 UI 高亮消费。

人工评审点：

- Compiler 是否越界承担 Runtime 职责。
- ExecutionPlan 是否足够支撑 M06 Runtime、M10 Cache、M11 RunSnapshot。

## 9. S5：Compile-only Workflow Gate

最终门禁不是“真实声学结果正确”，而是契约闭环正确。

门禁用例：

1. 加载 mock plugin manifest。
2. 注册 schema 与 node manifest。
3. 构造或加载 Blueprint Graph。
4. 运行 PinType 校验。
5. 编译为 ExecutionPlan。
6. 序列化 ExecutionPlan。
7. 对负向样例输出可定位 Diagnostic。

通过后，项目状态可从：

```text
M01 implemented candidate + M02-M05 planned
```

推进为：

```text
M01-M05 Contract Spine complete -> ready for M06 Runtime alignment
```

## 10. 风险与缓解

| 风险 | 等级 | 缓解 |
| --- | --- | --- |
| 文档状态滞后代码，导致重复实现 M01 | 高 | S0 先追平里程碑状态 |
| M02 再造 DomainRole/Capability | 高 | 强制复用 `core::BuiltinRegistry` |
| Schema 和 Manifest 混为一个大对象 | 高 | 分命名空间、分测试、分注册表 |
| Graph 直接服务 Runtime | 高 | Runtime 只能消费 ExecutionPlan |
| PinType 只校验 C++ 类型 | 高 | 类型维度必须包含声纳方程 capability、单位、坐标、信号域 |
| Compiler 执行算法逻辑 | 高 | Compiler 只静态校验和生成计划 |
| 过早接 Bellhop/真实模型 | 中 | 本阶段只用 mock provider |

## 11. Agent 执行队列

| 优先级 | 任务 | 模块 | 可交给 agent | 人工评审 |
| --- | --- | --- | --- | --- |
| P0 | M01 状态追平与验收清单 | Docs + M01 | 是 | 必须 |
| P0 | M02 接口骨架 + 失败路径测试 | M02 | 是 | 必须 |
| P0 | mock manifest 与 schema 示例 | M02 | 是 | 中等 |
| P1 | Blueprint Graph 数据结构与 serializer | M03 | 是 | 中等 |
| P1 | PinTypeRegistry 与能力校验 | M04 | 部分 | 必须 |
| P1 | GraphCompiler MVP 与 ExecutionPlan v0 | M05 | 部分 | 必须 |
| P1 | compile-only 集成测试 | M01-M05 | 部分 | 必须 |

## 12. 立即建议

下一次实现任务建议从 **M02 Schema / Plugin Manifest 的测试优先骨架** 开始，前置只做一次 M01 验收同步。

第一张实现任务应明确：

```text
目标：新增 schema/plugin 声明契约，不接 Runtime，不加载真实插件。
输入：复用 core::DomainRole、core::Capability、core::SignalDomain。
输出：mock manifest 可解析、校验、注册；错误能输出 diagnostics::Diagnostic。
验收：schema/plugin 单测 + mock manifest round-trip + 根目录质量门禁。
```

这一步完成后，M03/M04/M05 才有稳定声明输入，后续 Runtime、Cache、RunSnapshot 才不会继续被迫猜测工作流语义。

## 13. 2026-06-18 数据契约补充决议

M02 已进入可用骨架后，M03-M05 的后续 agent 必须同时遵守：

```text
执行计划/2026-06-18_固定数据契约与SDK_UI转译方案/README.md
```

该补充决议明确：

- Core/Runtime 只接受固定、版本化、可校验的 Canonical Data Contract。
- SDK 可以提供 C++ wrapper、Python dataclass 或插件本地类型，但必须经 adapter/translator 转成 canonical contract。
- UI 可以提供 Dataset Mapping Editor 或 Adapter Script Editor，但不能定义或复制核心类型规则。
- M03 Graph 预留 `adapter_id`、`dataset_mapping_id`、`schema_id`、`contract_version`。
- M04 PinType 只校验 canonical contract，复杂转换必须显式表达。
- M05 ExecutionPlan 不引用开发者私有类型，只引用 schema、version、adapter、manifest 和 capability。
