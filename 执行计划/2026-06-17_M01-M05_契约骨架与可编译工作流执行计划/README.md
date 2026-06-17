# OpenOcean 2026-06-17 M01-M05 契约骨架与可编译工作流执行计划

日期：2026-06-17  
时区：Asia/Shanghai  
规划视角：架构工程师 + 产品经理  
目标里程碑：M01-M05 Contract Spine / Compile-only Workflow  
状态：建议执行，等待 M00/D0.5 最后一轮基础设施收口后启动

## 1. 输入依据

本计划综合以下规划来源：

- `当前/智能体工作包/C++模块/M01_cpp_core_datatypes.md`
- `当前/智能体工作包/C++模块/M02_cpp_schema_plugin_manifest.md`
- `当前/智能体工作包/C++模块/M03_cpp_blueprint_graph.md`
- `当前/智能体工作包/C++模块/M04_cpp_pin_type_system.md`
- `当前/智能体工作包/C++模块/M05_cpp_graph_compiler.md`
- `当前/智能体工作包/C++模块/M06_cpp_dag_runtime.md`
- `当前/智能体工作包/C++模块/M10_cpp_cache_fingerprint.md`
- `当前/智能体工作包/C++模块/M11_cpp_provenance_runsnapshot.md`
- `网页/cpp_first_milestones.html`
- `网页/full_process.html`
- `网页/ai_agent_modules.html`
- `执行计划/2026-06-16_基础设施代码审计与加固计划/README.md`

历史网页规划给出的主线是：先稳定 C++ 核心 ABI 和数据契约，再做 Blueprint Graph、Compiler、Runtime、插件和 UI。当前工作包进一步把这条路线拆成 M00-M20，因此本计划把下一步收敛为 M01-M05。

## 2. 里程碑目标

本里程碑要形成 **可编译工作流契约**，而不是完整运行系统。

目标闭环：

```text
Plugin Manifest + Schema
  -> UI/CLI 可读取节点声明
  -> BlueprintGraph 保存用户工作流
  -> PinType 校验连接合法性
  -> GraphCompiler 输出 ExecutionPlan v0
  -> Runtime/Cache/RunSnapshot 后续可消费
```

产品可演示结果：

```text
加载一个 mock 插件 manifest
加载标准数据类型 schema
保存一个最小 workflow
校验 workflow 中的 data pin / exec pin
把 workflow 编译成 ExecutionPlan JSON
对非法连接输出可定位 Diagnostic
```

## 3. 范围边界

### 3.1 本阶段必须做

- M01 Core Datatypes。
- M02 Schema 与 Plugin Manifest。
- M03 Blueprint Graph。
- M04 Pin Type System。
- M05 Graph Compiler。
- 最小 mock workflow 示例。
- round-trip、失败路径和诊断定位测试。

### 3.2 本阶段只预留接口，不完整实现

- M06 Runtime：只消费 ExecutionPlan v0 的结构草案，不要求执行。
- M10 Cache：ExecutionPlan 中预留 plugin/schema/version/fingerprint 输入字段，不要求缓存命中。
- M11 RunSnapshot：ExecutionPlan 和 Diagnostic 保留 run/provenance 所需字段，不要求写出完整快照。

### 3.3 本阶段禁止扩大

- 不接真实 Bellhop。
- 不接 Python Worker。
- 不接 EXE 插件运行。
- 不做 UI 页面。
- 不做热更新。
- 不为了提前运行而绕过 Schema、PinType 或 Compiler。

## 4. 分阶段任务

### P0：D0.5 基础设施收口

目标：确认 M00 底座不会拖垮后续契约模块。

任务：

- 固化根目录质量门禁和 presets。
- 修正个人绝对路径和 pre-commit 跳过问题。
- 贯通 Error / Status / Diagnostic 上下文。
- 处理 ObjectPool、PooledPtr、ResourceManager 的生命周期风险。
- 修正静态分析脚本和边界检查遗漏。

验收：

- Agent 可以从根目录执行明确的 configure/build/test 命令。
- 诊断对象能保留 node、pin、field_path、suggestion。
- 基础设施高风险项不阻断 M01-M05。

### P1：M01 Core Datatypes

目标：建立标准数据对象，避免后续所有模块重复发明参数结构。

建议输出：

- `core::Value`
- `core::Unit`
- `core::Quantity`
- `core::Tensor`
- `core::Coordinate`
- `core::ParameterSet`
- `acoustics::SoundSpeedProfile`
- `acoustics::Bathymetry`
- `acoustics::SeabedSpec`

关键决策：

- 标准字段用强类型表达。
- 模型私有字段进入 ParameterSet 扩展域。
- 数值数组必须有 shape、dtype、unit、coordinate frame。
- 所有核心对象必须有 JSON round-trip 测试。

验收：

- 能表达发射、接收、水文、海面、海底、地形、声速剖面。
- 大数组移动语义和元数据不丢失。
- 缺字段、类型错误、单位错误有 Diagnostic。

### P2：M02 Schema 与 Plugin Manifest

目标：建立节点库和插件包的声明契约。

建议输出：

- `schema::Schema`
- `schema::Field`
- `schema::SchemaRegistry`
- `schema::SchemaValidator`
- `schema::ValidationResult`
- `plugin::PluginManifest`
- `plugin::NodeManifest`
- `plugin::Capability`
- `plugin::RuntimeRequirement`

关键决策：

- Schema 描述数据结构和节点参数。
- Manifest 描述插件包、ABI、版本、能力、运行时依赖。
- 插件版本和 Schema 版本必须进入后续 fingerprint 输入。
- Manifest 错误必须能定位字段路径。

验收：

- 一个 mock manifest 可解析、校验、注册。
- 缺字段、版本不兼容、能力声明错误有测试。
- 仅凭 Manifest 可以生成节点库所需的元数据。

### P3：M03 Blueprint Graph

目标：建立用户表达层的数据结构。

建议输出：

- `blueprint::Graph`
- `blueprint::Node`
- `blueprint::Pin`
- `blueprint::Edge`
- `blueprint::SubGraph`
- `blueprint::GraphMetadata`
- `blueprint::GraphSerializer`

关键决策：

- Graph 保留 UI 坐标、注释和用户 metadata。
- Graph 同时支持 data edge 与 exec edge。
- Runtime 不直接执行 Graph。
- Graph 保存格式必须 round-trip 不丢语义。

验收：

- 节点、Pin、连线、子图可增删改。
- 重复 ID、悬空边、非法端口有诊断。
- 最小 workflow 可保存再加载。

### P4：M04 Pin Type System

目标：在编译前发现连接错误。

建议输出：

- `types::PinType`
- `types::TypeId`
- `types::TypeRegistry`
- `types::TypeRelation`
- `types::UnitConstraint`
- `types::CapabilityConstraint`
- `types::ConversionRule`
- `types::TypeCheckResult`

关键决策：

- PinType 包含领域语义，不只是 C++ 类型。
- 隐式转换必须可解释。
- 复杂转换必须通过显式转换节点完成。
- TypeCheckResult 必须能给 UI 提示可选修复动作。

验收：

- 同类型连接通过。
- 单位不匹配、坐标系不匹配、能力缺失被拒绝。
- `ArrivalSet -> PressureField` 这类错误连接被拒绝。
- 显式转换节点路径可被诊断建议表达。

### P5：M05 Graph Compiler

目标：把用户图转换为 ExecutionPlan v0。

建议输出：

- `compiler::GraphCompiler`
- `compiler::CompileOptions`
- `compiler::CompileResult`
- `compiler::ExecutionPlan`
- `compiler::PlanNode`
- `compiler::PlanEdge`
- `compiler::TypeChecker`
- `compiler::UnitChecker`
- `compiler::CycleDetector`

关键决策：

- Compiler 输入 Graph，输出 ExecutionPlan。
- Compiler 不执行插件算法。
- 所有错误必须带 NodeId、PinId 或字段路径。
- ExecutionPlan 必须保留 plugin/schema/version/cache/provenance 的后续输入字段。

验收：

- 简单声场 mock 链路可编译为 ExecutionPlan。
- 数据依赖、执行依赖、控制流边界可以区分。
- 类型错误、单位错误、缺失输入、数据环有测试。
- 输出 ExecutionPlan JSON round-trip 稳定。

## 5. 跨模块集成测试

本里程碑必须有一个贯穿 M01-M05 的集成测试：

```text
load mock manifest
load schema registry
construct graph
validate pins
compile graph
serialize execution plan
```

建议示例：

```text
ManualSSPProvider.ssp
  -> BellhopLikeMock.ssp
  -> ChannelOutputMock.channel
```

负向示例：

```text
BellhopLikeMock.arrivals
  -> PressureFieldConsumer.pressure
```

预期：Compiler 拒绝，并输出包含 node、pin、type、suggestion 的 Diagnostic。

## 6. 人工评审门禁

| 门禁 | 触发点 | 必看内容 |
| --- | --- | --- |
| D0.5 | M00 收口后 | 质量门禁、诊断、资源安全 |
| D1 | M01 完成后 | Value/Unit/Tensor/ParameterSet 是否过度动态化 |
| D2 | M02 完成后 | Schema 与 Manifest 是否分离，版本规则是否稳定 |
| D3 | M03/M04 完成后 | Graph 表达层是否混入 Runtime 语义，PinType 是否足够领域化 |
| D4 | M05 完成后 | ExecutionPlan 是否足以支撑 M06/M10/M11，Compiler 是否越界执行 |

## 7. Agent 执行队列

| 优先级 | 任务 | 模块 | Agent 可独立做 | 人工评审 |
| --- | --- | --- | --- | --- |
| P0-0 | D0.5 基础设施收口 | M00 | 部分 | 必须 |
| P1-1 | Core Datatypes v0 | M01 | 是 | 必须 |
| P1-2 | Core Datatypes round-trip 测试 | M01 | 是 | 中等 |
| P2-1 | Schema v0 + Validator | M02 | 部分 | 必须 |
| P2-2 | Plugin Manifest v0 + 示例 | M02 | 部分 | 必须 |
| P3-1 | Blueprint Graph v0 | M03 | 是 | 中等 |
| P3-2 | Graph serializer round-trip | M03 | 是 | 中等 |
| P4-1 | PinType Registry + TypeRelation | M04 | 部分 | 必须 |
| P4-2 | 连接规则负向测试 | M04 | 是 | 中等 |
| P5-1 | Graph Compiler MVP | M05 | 部分 | 必须 |
| P5-2 | ExecutionPlan v0 JSON round-trip | M05 | 部分 | 必须 |
| P5-3 | M01-M05 集成 smoke | M01-M05 | 部分 | 必须 |

## 8. 风险清单

| 风险编号 | 风险 | 等级 | 缓解 |
| --- | --- | --- | --- |
| R-M01-01 | Value 过度动态化导致类型安全丢失 | 高 | 强类型核心 + ParameterSet 扩展域 |
| R-M02-01 | Schema 与 Manifest 混为一体 | 高 | 分目录、分类型、分测试 |
| R-M03-01 | Graph 混入 Runtime 状态 | 高 | Graph 只保留用户表达和 UI metadata |
| R-M04-01 | PinType 太宽导致错误连接漏检 | 高 | 从声学最小链路建立领域类型矩阵 |
| R-M05-01 | Compiler 执行插件逻辑 | 高 | Compiler 只生成计划，不执行算法 |
| R-M05-02 | Diagnostic 无法被 UI 高亮 | 高 | 所有错误必须绑定 node/pin/field_path |
| R-X-01 | 过早接真实模型分散注意力 | 中 | 本里程碑只用 mock manifest 和 mock workflow |
| R-X-02 | M00 收口不足影响后续模块 | 高 | D0.5 作为进入门禁 |

## 9. 验收命令建议

实现阶段建议使用根目录质量门禁作为最终验收入口：

```powershell
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

对于 Visual Studio 多配置生成器：

```powershell
ctest --test-dir build -C Debug --output-on-failure
```

本计划文件本身不要求运行编译或测试。

## 10. 结论

下一个里程碑应从“基础设施底座”进入“产品契约骨架”。

建议名称：**M01-M05 契约骨架与可编译工作流**。

它完成后，OpenOcean 才真正具备继续进入 M06 Runtime、M10 Cache、M11 RunSnapshot 的稳定输入。这个顺序比直接推进 Runtime 更稳，也更符合历史网页规划中“先定义数据契约，再接具体模型；先用户图，再执行图”的路线。