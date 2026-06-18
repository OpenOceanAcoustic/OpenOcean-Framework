# OpenOcean 被动声纳方程工作流系统架构审计

日期：2026-06-17  
视角：资深架构师 + 水声系统工程师  
审计范围：当前 Markdown 事实源、M00-M20 智能体工作包、评审材料、执行计划、里程碑状态  
结论等级：需要调整顶层领域语言，但不需要推翻 SDK、CLI、Python Worker、Blueprint/DAG、插件体系

## 1. 总体结论

当前文档的工程骨架是成立的：C++ First、Schema、Manifest、PinType、Blueprint Graph、Graph Compiler、DAG Runtime、Cache、RunSnapshot、SDK、CLI、Python Worker 这些方向都应该保留。

但当前文档的领域主线还不够准。现有 M13/M14 把重点放在“声场模型输出如何进入信号链路”，这只是中后段能力；真正需要做的是围绕声纳方程建立可组合、可校验、可复现的数据契约层：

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

因此架构语言应从“声场模型平台”升级为：

```text
面向声纳方程的低代码水声仿真与处理工作流系统
```

每个模块都应通过数据契约对外抽象。模块可以单独使用，也可以被编排成控制流、循环寻优、海底反演、实时仿真或离线批处理工作流。


### 1.1 数据契约落实原则：强类型主契约 + 扩展参数袋

本轮补充结论：声纳方程主链路的数据契约应直接落实为强类型对象，而不是用类似 Python **args、松散 JSON 或单一 ParameterSet 承载主语义。

必须强类型化的主契约包括：SourceState、SourceSignalSpec、EnvironmentState、PropagationRequest、PropagationProduct、NoiseModel/NoiseField、ReverberationModel/ReverberationField、ReceiverState、SignalFrame/ArrayTimeSeries、ProcessingResult、ResultArtifact。

ParameterSet、metadata、model_params、extended_params 或 Python **kwargs 只允许作为扩展参数袋，用于模型私有参数、实验参数、供应商扩展、AI 附加信息和临时研究字段；不得替代 SL/TL/NL/Receiver/Synthesis/Processing 的主契约字段。

工程判断：UI、CLI、SDK、Python Worker、TCP/UDP 实时输入、缓存和 RunSnapshot 都依赖稳定 schema。若主链路使用 **args 风格，会导致 Graph Compiler 无法判断 DomainRole、Capability、PhysicalAssumption、SignalDomain 和采样/坐标/单位约束，长期会破坏可组合性与可复现性。
## 2. 最高优先级问题

### P0-1：DT 概念需要拆分

用户描述中把“接收机即 DT”放在一起，这在声纳方程语义上容易误导。

建议拆成三个概念：

| 概念 | 应表达的对象 |
| --- | --- |
| Receiver / Array | 接收平台、阵列、姿态、位置、运动、接收指向性、传感器响应 |
| DI / Array Gain | 接收指向性指数、阵列增益、处理增益相关能力 |
| Detector / DT | 检测门限、判决规则、虚警概率、检测概率、输出事件 |

DT 不应作为接收机模块的名字。接收机是物理与阵列层，DT 是检测判决层。

### P0-2：SL 不应只叫发射机

如果系统主要围绕被动声纳方程，SL 更准确应是 Source Level，即目标或声源辐射源级。它可以来自舰船辐射噪声、脉冲源、连续源、通信源或主动发射机，但顶层契约应叫 Source，而不是固定叫 Transmitter。

建议：

```text
Source = 平台状态 + 辐射/发射指向性 + 信号/谱特性 + 运动学 + 源级模型
Transmitter = Source 的一种特化
```

### P0-3：TL 不应绑定单一声场模型输出

TL 模块的核心不是 Bellhop，也不是冲激响应，而是传播产品能力集合。

| 模型类型 | 典型输出能力 |
| --- | --- |
| 射线模型 | 到达结构、时延、幅度、相位、冲激响应、相干/非相干声压、TL |
| 简正波 | 相干/非相干声压、振速、模态信息 |
| 波数积分 | 声压、振速、频域传播响应 |
| 抛物方程 | 声压、振速、传播损失场 |
| 神经网络代理模型 | 预测 TL、声压场、环境反演结果、不确定度 |

所以 TL 应抽象为 `PropagationProvider + PropagationProduct`，而不是某一种模型输出结构。

## 3. 推荐领域分层

### 3.1 数据源层

所有模块输入都可以来自离线文件、内存对象、TCP、UDP、消息队列、实时传感器流或 AI/神经网络输出。

建议建立统一契约：

```text
DataSourceSpec
DataStreamSpec
DataSnapshot
DataFrame
DataClock
DataQuality
DataProvenance
```

每个领域对象都应支持 offline file input、live TCP/UDP stream input、generated/simulated input、AI provider input、replay input。

### 3.2 场景与环境层

环境模块不应只是声速剖面和地形。它是所有声学模块共享的时空状态。

建议契约：

```text
EnvironmentState
EnvironmentProvider
DynamicSeaSurface
OceanCurrentField
TemperatureSalinityDepthField
SoundSpeedField
Bathymetry
SeabedGeoacousticModel
BoundaryCondition
EnvironmentUncertainty
```

必须支持 2D、2.5D、3D、静态、动态、多时刻更新，以及来自神经网络反演的环境结果。

### 3.3 Source / SL 层

建议契约：

```text
SourceState
SourceKinematics
SourcePose3D
SourceRadiationPattern
SourceLevelModel
SourceSignalSpec
SourceTrajectory
```

`SourceSignalSpec` 应覆盖 pulse、continuous wave、broadband、narrowband、ship-radiated simulation signal、measured/replayed signal、user-defined waveform。

### 3.4 Propagation / TL 层

建议契约：

```text
PropagationRequest
PropagationProvider
PropagationCapability
PropagationProduct
ArrivalSet
ImpulseResponse
PressureField
ParticleVelocityField
TransferFunction
TransmissionLossField
CoherentPressure
IncoherentPressure
```

`PropagationProduct` 必须带 capability 标记。信号合成节点不能假设一定有冲激响应。

### 3.5 Noise / Reverberation / NL 层

建议契约：

```text
NoiseModel
NoiseField
AmbientNoiseSpec
PlatformSelfNoiseSpec
ShippingNoiseSpec
ReverberationModel
ReverberationField
ScatteringSurface
ScatteringVolume
```

NL 和混响不应混成一个泛型 noise 节点。混响有传播、边界散射、体散射和时延结构，应该作为独立能力进入合成链路。

### 3.6 Receiver / Array / DI 层

建议契约：

```text
ReceiverState
ReceiverPose3D
ReceiverKinematics
ReceiverDirectivityPattern
ArrayGeometry
HydrophoneSpec
SensorResponse
ArrayCalibration
ReceiveAperture
DirectivityIndex
```

接收机与信号处理之间要有清晰边界：接收机负责物理接收、阵列几何和传感器响应；波束形成、DOA、匹配场属于处理层。

### 3.7 Signal Synthesis 层

这是现有文档最需要补强的层。不同传播产品决定不同信号合成方法。

建议契约：

```text
SynthesisRequest
SynthesisMethod
SynthesisInputSet
SynthesizedSignal
ArrayTimeSeries
BasebandSignal
PassbandSignal
SamplingSpec
TimeFrequencyFrame
```

| 可用传播产品 | 合成策略 |
| --- | --- |
| ImpulseResponse | 时域卷积 |
| ArrivalSet | 多途延迟叠加，可含 Doppler、相位和幅度 |
| TransferFunction | 频域乘法后 IFFT 或频域处理 |
| PressureField | 按接收点/阵元采样，必要时插值 |
| ParticleVelocityField | 支持矢量传感器或强度相关处理 |
| TLField only | 只能做能量级或统计级合成，不能假装生成相干波形 |

### 3.8 Signal Processing / AI Processing 层

建议契约：

```text
ProcessingRequest
ProcessingProvider
BeamformingResult
DOAEstimate
MatchedFieldResult
DetectorOutput
ClassifierOutput
InversionResult
ResultStream
ResultArtifact
VisualizationSpec
```

AI 方法应作为 `ProcessingProvider` 或 `EnvironmentProvider` 的一种实现，不应破坏统一数据契约。

## 4. 对现有 M00-M20 的审计结论

| 模块 | 当前判断 | 建议调整 |
| --- | --- | --- |
| M00 基础设施 | 保留 | 增加 domain contract lint，确保领域类型、单位、坐标系、时间轴不被动态字段吞掉 |
| M01 Core Datatypes | 必须扩展 | 增加 Source、Receiver、Environment、PropagationProduct、Signal、Result 的核心数据骨架 |
| M02 Schema/Manifest | 必须扩展 | Manifest 增加 domain_role、capabilities、input_modes、streaming_modes、physical_assumptions |
| M03 Blueprint Graph | 保留 | Graph 需要支持 offline/live/replay 数据源节点和控制流节点的可视化元数据 |
| M04 Pin Type System | 必须扩展 | PinType 要表达声纳方程角色、传播产品能力、信号域、采样率、坐标系、单位、相干性 |
| M05 Graph Compiler | 必须扩展 | Compiler 要校验声纳方程链路合法性，而不只是 DAG 合法性 |
| M06 Runtime | 保留 | 需要支持流式输入、长任务、可取消迭代、实时/离线时钟 |
| M07 Builtin Nodes | 应重排 | 第一批内置节点应围绕 Source、Environment、Propagation、Noise、Receiver、Synthesis、Processing |
| M08 Command Runtime | 保留 | 外部声场模型、海洋环境模型、遗留仿真程序都可通过此层接入 |
| M09 Python Worker | 保留 | AI 环境反演、AI 信号处理、实验算法适合放在 Python Worker |
| M10 Cache | 必须增强 | 缓存指纹必须包含环境版本、模型能力、物理假设、坐标系、时间窗、采样配置 |
| M11 RunSnapshot | 必须增强 | 快照必须记录声纳方程链路、数据源、模型版本、环境状态、随机种子、不确定度 |
| M12 Control Flow | 关键模块 | 海底反演、环境寻优、声场循环计算、参数扫描都依赖它，应提前设计契约 |
| M13 Channel Signal Chain | 需要改名或扩展 | 应从 Channel Signal Chain 扩展为 Sonar Equation Signal Synthesis |
| M14 Bellhop Wrapper | 保留但降级 | Bellhop 是第一个 PropagationProvider，不是 TL 抽象本身 |
| M15 CLI | 保留 | CLI 增加 contract validate、capability inspect、workflow dry-run |
| M16 HTML Report | 保留 | 报告应展示声纳方程链路、能力缺口、假设和复现信息 |
| M17 Runner API | 保留 | API 要允许模块单独调用，也允许工作流调用 |
| M18 UI Integration | 保留 | UI 节点库应按声纳方程角色分组，不按底层模型分组 |
| M19 Hot Reload | 保留但后置 | 模型能力和 Schema 版本稳定后再做 |
| M20 E2E | 必须重写用例 | E2E 应有完整 SL/TL/NL/Receiver/Synthesis/Processing golden workflow |

## 5. 必须新增的一等契约

### 5.1 DomainRole

Manifest 中每个节点必须声明领域角色：

```text
Source
Environment
Propagation
Noise
Reverberation
Receiver
Synthesis
Processing
Detection
Inversion
Visualization
DataSource
DataSink
Control
```

### 5.2 Capability

Capability 不能只描述运行时依赖，还要描述物理输出能力：

```text
provides.arrivals
provides.impulse_response
provides.coherent_pressure
provides.incoherent_pressure
provides.particle_velocity
provides.transmission_loss
provides.noise_field
provides.reverberation_field
provides.array_timeseries
provides.doa_estimate
provides.matched_field_result
supports.streaming_input
supports.offline_file_input
supports.uncertainty_output
```

### 5.3 PhysicalAssumption

每个模型节点必须显式声明物理假设：

```text
dimension: 2D | 2.5D | 3D
domain: time | frequency | time_frequency
coherence: coherent | incoherent | statistical
geometry: range_depth | range_azimuth_depth | cartesian_3d
boundary_model
source_motion_model
receiver_motion_model
doppler_support
valid_frequency_band
valid_range
```

### 5.4 SignalDomain

信号类 Pin 必须声明：

```text
time_domain
frequency_domain
baseband
passband
complex_envelope
array_timeseries
beam_domain
feature_stream
event_stream
```

## 6. 控制流与工作流审计

当前 M12 已经提到条件、循环、参数扫描、寻优和子工作流，这是正确方向。但对于水声系统，控制流必须支持以下典型模式。

### 6.1 海底/环境反演

```text
ObservedSignal
  -> InitialEnvironment
  -> PropagationProvider
  -> SignalSynthesis
  -> Misfit
  -> Optimizer
  -> UpdatedEnvironment
  -> loop until stop condition
```

这要求 EnvironmentState、PropagationRequest、SynthesizedSignal、ObjectiveMetric 都是可缓存、可快照、可比较的契约对象。

### 6.2 实时输入仿真

```text
TCP/UDP DataSource
  -> FrameClock
  -> Receiver/Source state update
  -> Propagation update or cached propagation lookup
  -> Signal synthesis
  -> Processing
  -> ResultStream
```

这要求 Runtime 支持离线时钟、实时墙钟、回放时钟三种模式。

### 6.3 多模型能力降级

当传播模型只提供 TLField 而没有 ImpulseResponse 时，系统不能继续走相干波形合成路径。Compiler 应给出诊断：

```text
当前链路需要 impulse_response，但节点 RAMProvider 只提供 pressure_field / particle_velocity。
建议：使用 PressureFieldSampler，或改用 energy-level synthesis，或更换支持 arrivals/impulse_response 的传播模型。
```

## 7. 对 UI 接入的审计结论

UI 未来不应该展示一堆底层 C++ 类，而应该按声纳方程角色组织节点库：

```text
数据源
场景/环境
声源/目标 SL
传播/TL
噪声/NL
混响/RL
接收机/阵列/DI
信号合成
信号处理
检测/识别/反演
结果输出
控制流
```

每个节点卡片应展示：

- DomainRole
- 输入输出 Pin 类型
- 可提供 Capability
- 支持 offline/live/replay
- 物理假设
- 适用频段/维度/坐标系
- 是否可缓存
- 是否可流式运行

## 8. 保留项

以下设计不需要推翻：

- SDK 作为外部开发入口。
- CLI 作为 agent、CI、批处理和科研自动化入口。
- Python Worker 作为 AI、实验算法和依赖复杂算法的隔离运行时。
- Command Runtime 作为遗留声场模型和外部 EXE 的适配层。
- Blueprint Graph 作为用户表达层。
- ExecutionPlan/DAG Runtime 作为运行层。
- Cache/RunSnapshot 作为复现与审计底座。

但它们都必须围绕上述领域契约重新收紧。

## 9. 建议立即修改的文档

| 优先级 | 文档 | 修改内容 |
| --- | --- | --- |
| P0 | `当前/智能体工作包/C++模块/M01_cpp_core_datatypes.md` | 增加声纳方程核心数据对象 |
| P0 | `当前/智能体工作包/C++模块/M02_cpp_schema_plugin_manifest.md` | 增加 DomainRole、Capability、PhysicalAssumption、InputMode |
| P0 | `当前/智能体工作包/C++模块/M04_cpp_pin_type_system.md` | 增加传播产品、信号域、声纳方程角色 Pin 类型 |
| P0 | `当前/智能体工作包/C++模块/M05_cpp_graph_compiler.md` | 增加链路能力校验和物理假设校验 |
| P0 | `当前/智能体工作包/C++模块/M13_cpp_channel_signal_chain.md` | 扩展为声纳方程信号合成契约 |
| P1 | `当前/智能体工作包/C++模块/M12_cpp_control_flow.md` | 增加反演、寻优、实时流、回放时钟控制流 |
| P1 | `当前/智能体工作包/C++模块/M17_cpp_runner_api.md` | 支持模块单独调用与工作流调用 |
| P1 | `当前/智能体工作包/C++模块/M18_react_flow_cpp_integration.md` | UI 节点按声纳方程角色组织 |
| P1 | `执行计划/2026-06-17_M01-M05_契约骨架与可编译工作流执行计划/README.md` | 把 M01-M05 的 mock workflow 从 Bellhop-like 链路改为声纳方程最小链路 |

## 10. 审计结论

OpenOcean 当前工程骨架可以承载目标，但文档必须尽快把“声纳方程领域契约”升到第一层。

下一步不是改 SDK/CLI/Python Worker 的方向，而是先冻结：

```text
DomainRole
Capability
PhysicalAssumption
DataSourceSpec
EnvironmentState
SourceState
PropagationProduct
Noise/Reverberation contracts
ReceiverState
SynthesisRequest
ProcessingResult
```

这些契约冻结后，UI、CLI、SDK、Python Worker、实时 TCP/UDP、神经网络反演、外部声场模型才能稳定接入。
