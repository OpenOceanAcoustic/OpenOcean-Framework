# M05 C++ Graph Compiler

## 1. 模块目标

将 Blueprint Graph 编译为 ExecutionPlan，完成静态校验、DAG 提取和控制流边界识别。

本模块是 C++ First 架构的一部分，输出必须能够被后续 Agent、人工开发者、评审者和测试系统直接消费。文档中的类名、文件路径和验收标准应作为实现时的默认约束；如果代码库已有更成熟的局部约定，应在不破坏模块边界的前提下沿用。

## 2. 上游依赖

M03, M04

Agent 开工前必须确认上游模块的公开头文件、测试夹具或 mock 已存在。如果上游尚未实现，可以先建立最小 mock，但 mock 必须位于测试或示例区域，不能污染正式 API。

## 3. 模块边界

### 3.1 本模块负责

Compiler 输入 Graph，输出 ExecutionPlan；所有错误必须带 NodeId、PinId 或字段路径；不能在编译期执行插件算法。

### 3.2 本模块不负责

- 不实现与当前模块无关的 UI 细节。
- 不引入跨模块的大型重构。
- 不把临时测试代码放入公共头文件。
- 不绕过 Schema、类型系统、运行时或错误模型中的既定边界。

## 4. 建议文件拆分

- cpp/include/openocean/compiler/*.hpp
- cpp/src/compiler/*.cpp
- cpp/tests/compiler/*.cpp

文件命名可以根据现有工程风格调整，但必须保持 include、src、tests 三类职责清晰。公共 API 放入 cpp/include/openocean，内部实现放入 cpp/src，测试放入 cpp/tests。

## 5. 关键类拆分

- compiler::GraphCompiler
- compiler::CompileOptions
- compiler::CompileResult
- compiler::ExecutionPlan
- compiler::PlanNode
- compiler::PlanEdge
- compiler::TypeChecker
- compiler::UnitChecker
- compiler::CycleDetector
- compiler::Diagnostic

每个公开类都需要明确：所有权、线程安全、异常策略、序列化策略、与插件 ABI 的关系。若类会被插件使用，必须避免暴露 STL ABI 不稳定细节到 C ABI 边界。

## 6. 数据契约与接口约束

Compiler 输入 Graph，输出 ExecutionPlan；所有错误必须带 NodeId、PinId 或字段路径；不能在编译期执行插件算法。

接口输入必须具备可校验性。对于参数、Schema、Pin、ExecutionPlan、RunSnapshot 等核心对象，必须提供 round-trip 测试，保证保存后再加载不会丢失语义。

## 7. 实现步骤

1. 结构校验
1. 类型校验
1. 单位校验
1. 能力校验
1. 拓扑排序
1. 控制流切分
1. 生成 ExecutionPlan
1. 输出诊断

实现时建议每完成一个步骤就补一个最小测试。不要等全部实现完成后再一次性补测试，因为该项目模块依赖深，后补测试很容易漏掉失败路径。

## 8. 失败模式

- 输入缺失或字段类型不匹配。
- 上游模块未实现或 mock 行为与真实接口不一致。
- 序列化 round-trip 后语义变化。
- 资源释放、取消、异常路径没有覆盖。
- 插件版本、Schema 版本或缓存指纹没有进入审计记录。

## 9. 测试矩阵

- 正常图
- 缺失输入
- 类型错误
- 单位错误
- 数据环
- exec flow
- subgraph
- diagnostic 精度

测试命名建议使用 	est_<module>_<behavior> 形式。核心模块必须覆盖成功路径、失败路径、边界输入、空输入、重复调用和序列化场景。

## 10. 覆盖率要求

- 核心类和纯逻辑函数目标覆盖率：95%。
- 与外部进程、Python、UI、文件系统强相关的模块允许用 mock 和集成测试补足。
- 每个模块必须至少包含一个 smoke test。
- 任何影响 ABI、Schema、缓存、RunSnapshot 的变更必须包含回归测试。

## 11. 验收标准

- 简单声场链路可编译；错误定位可被 UI 高亮；覆盖率 95%

验收时需要同时检查代码、测试、示例和文档。若模块只实现了 happy path，不视为完成。

## 12. Agent 交付物

- 新增或修改的头文件。
- 新增或修改的源文件。
- 单元测试文件。
- 必要的 mock、testdata 或 example。
- 更新后的 CMake target。
- 更新后的文档或 README。
- 验收命令输出摘要。

## 13. 风险与评审关注点

编译器承担运行时职责会导致难测试。

评审时应优先看失败路径、所有权、线程安全、版本兼容、测试覆盖和跨模块耦合。任何为了快速通过测试而破坏公共接口边界的实现都应退回。

## 14. 2026-06-17 被动声纳方程契约补充

Graph Compiler 必须校验声纳方程链路，而不只是校验 DAG 拓扑。

新增编译期校验：

- DomainRole 顺序和组合合法性。
- PropagationProduct capability 是否满足下游 SynthesisMethod。
- Source、Environment、Receiver 的时间轴、坐标系和单位是否一致。
- 声场模型 physical_assumptions 是否覆盖 workflow 要求。
- 实时输入节点是否连接到支持 streaming 的下游节点。
- 循环/寻优工作流是否有停止条件、最大迭代次数和可取消机制。

最小正向样例：

```text
ManualSource.source
  -> StaticEnvironment.environment
  -> RayPropagationMock.propagation_product(arrivals, impulse_response)
  -> AmbientNoiseMock.noise_field
  -> TowedArrayReceiver.receiver
  -> TimeDomainSynthesizer.array_timeseries
  -> Beamformer.doa_estimate
```

最小负向样例：

```text
PEPropagationMock.propagation_product(pressure_field, particle_velocity)
  -> TimeDomainImpulseSynthesizer.requires(impulse_response)
```

预期诊断应包含 node、pin、required_capability、provided_capability、suggestion。

## 15. 2026-06-18 固定数据契约与 SDK/UI 转译补充

M05 Compiler 必须以 Canonical Data Contract 为唯一执行边界。

新增约束：

- `ExecutionPlan v0` 不得引用开发者 C++ 类型或 Python 类。
- `ExecutionPlan v0` 应记录 `schema_id`、`contract_version`、`adapter_id`、plugin version 和 ABI version。
- Compiler 必须校验 Graph 中的 mapping/adapter 引用是否满足输入输出 PinType。
- 缺少 adapter、adapter 输出 schema 不匹配、字段映射缺失、单位或坐标系不匹配时必须拒绝编译。
- 诊断必须定位到 node、pin、field_path 或 adapter_id，并给出可执行 suggestion。
