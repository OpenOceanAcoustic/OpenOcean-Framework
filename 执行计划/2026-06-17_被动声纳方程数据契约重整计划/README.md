# OpenOcean 被动声纳方程数据契约重整计划

日期：2026-06-17  
来源评审：`评审/2026-06-17_被动声纳方程工作流系统架构审计/README.md`  
目标：在不推翻现有 SDK、CLI、Python Worker、Blueprint/DAG 架构的前提下，把当前 M01-M05 契约骨架调整为声纳方程驱动的节点契约解释体系。

## 1. 目标闭环

第一阶段不接真实复杂模型，也不冻结所有算法的具体物理字段。先用 mock provider 打通最小节点解释链路：

```text
SourceState + SourceSignalSpec
  -> EnvironmentState
  -> PropagationProviderMock
  -> PropagationProduct
  -> NoiseModel + ReceiverState
  -> ContractInterpreter
  -> SignalSynthesisMock
  -> ProcessingMock
  -> ResultArtifact
```

验收目标：

- 每个节点都有 DomainRole。
- 每个输出都有 Capability。
- 每个输出都有 DataProductDescriptor。
- 每个算法输入都有 InputRequirementDescriptor。
- Compiler 能拒绝能力不匹配的链路。
- ExecutionPlan 能保存声纳方程角色、物理假设、输入模式和缓存指纹输入。
- RunSnapshot 后续能追溯环境、声源、传播模型、接收机、解释结果、转换建议和处理结果。


## 1.1 节点契约落地规则

- 声纳方程主链路必须使用可解释的节点契约，不能以 **args、任意 JSON 或巨型 ParameterSet 作为主要对外抽象。
- SourceState、EnvironmentState、PropagationProduct、NoiseField、ReverberationField、ReceiverState、SignalFrame、ProcessingResult、ResultArtifact 等稳定对象仍需具备明确字段、单位/坐标/时间语义、序列化、反序列化和校验。
- 不要求所有模型输出同一种统一物理数据本体。不同模型可以输出 arrival、pressure、TL、transfer function、particle velocity、AI artifact 或私有格式，但必须声明 DataProductDescriptor。
- 不要求所有算法吃同一种输入类。算法必须声明 InputRequirementDescriptor，说明需要的 capability、单位、坐标、采样、相干性、接收机几何和物理假设。
- Compiler/Interpreter 根据 provide/require 做能力协商：直接兼容、建议 adapter、需要有损确认、明确拒绝。
- ParameterSet、metadata、model_params、extended_params 和 Python **kwargs 只用于扩展域：模型私有参数、供应商字段、AI 置信度/附加信息、实验性研究参数。
- M02/M04/M05/M13 必须能根据节点解释结果校验 DomainRole、Capability、InputMode、StreamingMode、PhysicalAssumption、SignalDomain、单位、坐标和采样，不能要求 UI 或 Python Worker 自行猜测参数含义。
## 2. P0 文档修改队列

| 顺序 | 文件 | 修改目标 |
| --- | --- | --- |
| P0-1 | `当前/智能体工作包/C++模块/M01_cpp_core_datatypes.md` | 增加 SourceState、EnvironmentState、PropagationProduct、ReceiverState、Signal、ProcessingResult |
| P0-2 | `当前/智能体工作包/C++模块/M02_cpp_schema_plugin_manifest.md` | 增加 DomainRole、Capability、PhysicalAssumption、InputMode、StreamingMode |
| P0-3 | `当前/智能体工作包/C++模块/M04_cpp_pin_type_system.md` | 增加声纳方程角色 Pin、传播产品能力 Pin、信号域 Pin、相干性/单位/坐标系校验 |
| P0-4 | `当前/智能体工作包/C++模块/M05_cpp_graph_compiler.md` | 增加链路能力校验、物理假设校验、合成方法可用性诊断 |
| P0-5 | `当前/智能体工作包/C++模块/M13_cpp_channel_signal_chain.md` | 从 channel/signal chain 改为 Node Contract Interpreter / Validator |

## 3. P1 文档修改队列

| 顺序 | 文件 | 修改目标 |
| --- | --- | --- |
| P1-1 | `当前/智能体工作包/C++模块/M12_cpp_control_flow.md` | 增加海底反演、参数寻优、实时流、回放时钟控制流 |
| P1-2 | `当前/智能体工作包/C++模块/M06_cpp_dag_runtime.md` | 增加离线时钟、实时墙钟、回放时钟、长任务取消 |
| P1-3 | `当前/智能体工作包/C++模块/M10_cpp_cache_fingerprint.md` | 缓存键纳入环境版本、物理假设、采样配置、模型能力 |
| P1-4 | `当前/智能体工作包/C++模块/M11_cpp_provenance_runsnapshot.md` | 快照记录声纳方程链路、模型能力、数据源、随机种子、不确定度 |
| P1-5 | `当前/智能体工作包/C++模块/M17_cpp_runner_api.md` | 支持模块单独调用和完整工作流调用 |
| P1-6 | `当前/智能体工作包/C++模块/M18_react_flow_cpp_integration.md` | UI 节点库按声纳方程角色分组 |

## 4. 建议新增标准类型清单

### M01 Core Datatypes

```text
SourceState
SourcePose3D
SourceKinematics
SourceRadiationPattern
SourceSignalSpec
EnvironmentState
SoundSpeedField
TemperatureSalinityDepthField
OceanCurrentField
DynamicSeaSurface
SeabedGeoacousticModel
PropagationRequest
PropagationProduct
ReceiverState
ArrayGeometry
ReceiverDirectivityPattern
SignalFrame
ArrayTimeSeries
ProcessingResult
ResultArtifact
```

### M02 Schema / Manifest

```text
DomainRole
Capability
PhysicalAssumption
InputMode
StreamingMode
OutputMode
ModelValidity
UncertaintySpec
```

### M04 PinType

```text
PinRole
PropagationProductType
SignalDomain
CoherenceMode
CoordinateFrame
SamplingConstraint
UnitConstraint
CapabilityConstraint
```

## 5. 最小工作流样例

### 正向样例

```text
ManualSource.source
  -> StaticEnvironment.environment
  -> RayPropagationMock.propagation_product(arrivals, impulse_response)
  -> AmbientNoiseMock.noise_field
  -> TowedArrayReceiver.receiver
  -> ContractInterpreter.match
  -> TimeDomainSynthesizerMock.array_timeseries
  -> Beamformer.doa_estimate
  -> ReportSink.artifact
```

### 负向样例

```text
PEPropagationMock.propagation_product(pressure_field, particle_velocity)
  -> TimeDomainImpulseSynthesizer.requires(impulse_response)
```

预期：Compiler 拒绝，并诊断：

```text
节点 TimeDomainImpulseSynthesizer 需要 coherent_time_domain 或 impulse_response。
上游 PEPropagationMock 只声明 pressure_field / particle_velocity。
建议：插入已声明的 PressureFieldSampler adapter，改用 energy-level algorithm，或更换支持 arrival_set/impulse_response 的传播模型。
```

## 6. 人工评审门禁

| 门禁 | 触发点 | 必看内容 |
| --- | --- | --- |
| D-Sonar-1 | M01 修改后 | Source/Environment/Receiver/PropagationProduct 是否足够表达用户描述的 SL/TL/NL/接收机 |
| D-Sonar-2 | M02 修改后 | DomainRole、Capability、PhysicalAssumption 是否能描述射线、简正波、波数积分、PE、AI provider |
| D-Sonar-3 | M04/M05 修改后 | Compiler 是否能拒绝能力不匹配链路 |
| D-Sonar-4 | M13 修改后 | Node Contract Interpreter 是否能解释 DataProduct/InputRequirement，并在直接兼容、adapter、有损转换、非法连接之间给出可审计结果 |
| D-Sonar-5 | M12 修改后 | 海底反演和循环声场寻优是否能被表达、取消、缓存和复现 |
| D-Sonar-6 | M01/M02/M04/M05/M13 修改后 | 主链路是否为可解释契约；ParameterSet/**kwargs 是否仅用于扩展域，而不是替代 Source/Environment/Propagation/Noise/Receiver/Signal/Result 或 DataProduct/InputRequirement 主语义 |

## 7. 禁止事项

- 不把所有声学参数塞进一个巨型 `ParameterSet`。
- 不做一个统一物理数据本体来吞掉所有模型输出。
- 不把具体算法输入字段提前固化成全局公共契约。
- 不要求所有声场模型都输出冲激响应。
- 不把 DT 当作接收机模块名。
- 不让 UI 复制后端类型规则。
- 不为了演示而绕过 Capability 和 PinType 校验。
- 不把 AI 模型作为特殊通道绕过 EnvironmentProvider 或 ProcessingProvider 契约。

## 8. 推荐执行顺序

```text
1. 修改 M01/M02/M04/M05/M13 文档，M13 先落为 Node Contract Interpreter / Validator
2. 更新 M01-M05 执行计划中的 mock workflow
3. 更新 M12/M06/M10/M11 文档以支持反演与实时流
4. 更新 M17/M18 文档以支持模块单独调用和 UI 节点分组
5. 再进入实现
```

## 9. 结论

本计划是对当前 M01-M05 契约骨架的领域校准，不是重开架构。

正确顺序是先冻结节点解释和校验元契约，再接真实 Bellhop/Kraken/RAM/PE/AI provider。

这里冻结的不是一个统一物理数据本体，而是 DataProductDescriptor、InputRequirementDescriptor、Capability、PhysicalAssumption、Unit、Coordinate、Sampling、AdapterSuggestion 和结构化诊断。这样 UI、SDK、CLI、Python Worker 和实时 TCP/UDP 才能以同一套解释规则接入异构模型和异构算法。
