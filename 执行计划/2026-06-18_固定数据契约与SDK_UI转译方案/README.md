# OpenOcean 固定数据契约与 SDK/UI 转译方案

日期：2026-06-18  
时区：Asia/Shanghai  
来源：2026-06-18 数据契约、SDK 插件开发体验、UI 数据集转译边界讨论  
适用里程碑：M02-M05 契约骨架，后续影响 M08/M09/M17/M18

## 1. 结论

本轮结论是：**核心层固定契约，SDK 层提供类型化封装，UI 层提供数据集映射与转译工具。**

三者必须分离：

```text
Core / Runtime
  只接受固定、版本化、可校验的 Canonical Data Contract

SDK / Plugin
  允许开发者使用 C++ wrapper、Python dataclass 或本地模型类型
  但必须通过 adapter/translator 转成 Canonical Data Contract

UI / Dataset Mapping
  允许编辑字段映射、单位映射、数据集导入脚本和轻量转译代码
  但不能重新定义 Core 契约，也不能复制后端 PinType/Capability 规则
```

这意味着 OpenOcean 不应把开发者自定义结构直接作为 Runtime、Compiler 或 Cache 的边界对象。开发者可以拥有自己的输入输出类型，但它们只是 SDK 体验层类型；进入框架内部前必须转译为标准契约对象。

## 2. 架构决策

### D1 固定核心数据契约

核心层必须拥有稳定、版本化的数据契约，例如：

- `core::Value`
- `core::Tensor`
- `core::Quantity`
- `core::ParameterSet`，仅作为扩展域
- `acoustics::SourceState`
- `acoustics::EnvironmentState`
- `acoustics::PropagationProduct`
- `acoustics::ReceiverState`
- `signal::SignalFrame`
- `signal::ProcessingResult`
- 后续 M03-M05 产生的 `Schema`、`PinType`、`ExecutionPlan`

这些对象是 Compiler、Runtime、Cache、RunSnapshot、CLI、UI、Python Worker 的共同语言。

### D2 SDK 预留封装，不把继承基类作为唯一 ABI

SDK 可以提供开发便利层，例如：

```cpp
class MyPropagationNode : public sdk::Node<MyInput, MyOutput> {
public:
    MyOutput run(const MyInput& input);
};
```

但这类继承只应作为 SDK 源码体验，不应成为唯一跨动态库 ABI 边界。C++ 继承跨动态库会引入编译器版本、RTTI、异常、STL ABI 和生命周期风险。

更稳的边界是：

```text
Plugin Manifest
  -> 声明 node id、schema id、capability、contract version、adapter id

SDK Adapter
  -> 把 MyInput/MyOutput 转成 Canonical Data Contract

Runtime
  -> 只消费 Canonical Data Contract，不依赖 MyInput/MyOutput
```

### D3 UI 提供 Mapping/Adapter Editor，不定义核心契约

UI 可以暴露 C++ 或 Python 编辑器模块，但定位应是：

```text
Dataset Mapping Editor
Adapter Script Editor
Schema Preview / Validation Panel
```

UI 允许做：

- 数据集字段映射，例如 CSV/HDF5/NetCDF 字段到 `SourceState`。
- 单位、坐标系、时间轴、采样率映射。
- Python/C++ 转译脚本编辑。
- Schema 预览、字段缺失提示、类型不匹配提示。
- 调用后端 validate/compile API 并展示诊断。

UI 不允许做：

- 重新定义 Core 数据契约。
- 复制 PinType、Capability、PhysicalAssumption 规则。
- 绕过 SchemaValidator、TypeRegistry 或 GraphCompiler。
- 让任意 JSON、`kwargs` 或大 ParameterSet 替代声源、环境、传播、接收机、信号和结果主契约。

## 3. 对 M02-M05 的影响

### M02 Schema / Plugin Manifest

M02 已建立 Schema 与 Plugin Manifest 骨架。后续增强时必须补入：

- contract id / schema id 的稳定命名。
- contract version 与兼容策略。
- adapter id / translator id 预留字段。
- 明确区分 data schema、parameter schema、plugin manifest。
- Manifest 只声明能力和转换边界，不承载插件私有实现结构。

### M03 Blueprint Graph

M03 Graph 只保存用户表达层：

- 节点引用 `NodeManifest::id`。
- Pin 引用 schema id、pin id、capability constraint。
- Graph 可以保存 UI metadata、dataset mapping 引用、adapter 引用。
- Graph 不能保存 Runtime 私有对象，也不能保存开发者 SDK 私有类型。

### M04 Pin Type System

M04 必须把 Canonical Data Contract 作为类型系统根：

- `PinType` 描述领域契约，不是 C++ 类名。
- 能力、单位、坐标系、信号域、采样约束来自 Core/M02。
- SDK 自定义类型只有转译成 canonical pin contract 后才可参与连接校验。
- 复杂转换必须显式通过 adapter/conversion node 表达。

### M05 Graph Compiler

M05 Compiler 必须输出以 Canonical Data Contract 为边界的 `ExecutionPlan v0`：

- ExecutionPlan 不引用开发者 C++ 类型或 Python 类。
- ExecutionPlan 可引用 adapter id、schema id、contract version。
- Compiler 必须校验 mapping/adapter 是否满足输入输出 PinType。
- 所有错误必须定位到 node id、pin id、field_path 或 adapter id。

## 4. Agent 续作指令

后续 agent 继续里程碑节点开发时，必须按以下路线执行：

```text
M03 Blueprint Graph
  -> 在 Graph Node/Pin 中引用 Manifest、Schema、PinType 的稳定 id
  -> 预留 dataset_mapping_id / adapter_id
  -> 不引入 Runtime 私有结构

M04 Pin Type System
  -> 定义 Canonical PinType
  -> 校验 SDK/UI 转译后的 canonical contract
  -> 复杂转换必须要求显式 conversion node

M05 Graph Compiler
  -> Graph + Manifest + Schema + PinType -> ExecutionPlan v0
  -> ExecutionPlan 记录 schema id、contract version、adapter id
  -> 诊断必须能指出 mapping/adapter/schema/pin 的具体错误位置

M17/M18 UI/API
  -> UI 只编辑 Graph、mapping、adapter script
  -> validate/compile 规则来自后端
  -> 前端不复制后端类型系统
```

## 5. 验收样例

### 正向路径

```text
dataset.csv
  -> DatasetMapping(source_fields -> SourceState)
  -> ManualSource.source
  -> StaticEnvironment.environment
  -> RayPropagationMock.propagation_product(arrivals, impulse_response)
  -> TimeDomainSynthesizer.array_timeseries
  -> Beamformer.doa_estimate
  -> ReportSink.artifact
```

验收点：

- Mapping 能被保存、加载和校验。
- 输入数据经 adapter 转成 canonical contract。
- Graph round-trip 不丢失 adapter/mapping 引用。
- Compiler 输出 ExecutionPlan v0。

### 负向路径

```text
developer MyPropagationOutput
  -> 未声明 adapter
  -> 直接连接 TimeDomainSynthesizer.requires(impulse_response)
```

预期：

- Compiler 拒绝。
- 诊断包含 `node_id`、`pin_id`、`adapter_id` 或 `field_path`。
- suggestion 指向“声明 adapter/translator，或改用可提供 impulse_response 的 canonical contract”。

## 6. 禁止事项

- 不把所有数据统一塞进一个巨大 `ParameterSet`。
- 不把 SDK 自定义类型暴露成 Runtime 稳定输入。
- 不把 C++ 继承基类作为唯一插件 ABI。
- 不让 UI 定义或复制核心类型规则。
- 不让任意 JSON、Python `dict`、`kwargs` 绕过 Schema/PinType/Compiler。
- 不在 M03-M05 阶段接入真实 Bellhop/Kraken/RAM/PE 作为主目标。

## 7. 下一步

本方案应作为 M03-M05 的附加约束。下一位 agent 开发 M03 时，应先在 Blueprint Graph 模型中落实：

- `schema_id`
- `contract_version`
- `adapter_id`
- `dataset_mapping_id`
- UI metadata 与 execution contract 分离

完成 M03 后，再由 M04 统一校验 canonical pin contract，最后由 M05 编译为 `ExecutionPlan v0`。
