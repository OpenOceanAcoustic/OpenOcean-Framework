# M00-M04 被动声纳方程主线复审与 agent 思想钢印

日期：2026-06-18  
视角：资深架构师 + 水声系统工程师  
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`  
文档依据：
- `评审/2026-06-17_被动声纳方程工作流系统架构审计/README.md`
- `执行计划/2026-06-17_被动声纳方程数据契约重整计划/README.md`
- `执行计划/2026-06-18_固定数据契约与SDK_UI转译方案/README.md`
- `代码评审/2026-06-18/M02_schema_plugin_manifest_开发报告.md`
- `代码评审/2026-06-18/M03_blueprint_graph_开发报告.md`
- `代码评审/2026-06-18/M04_pin_type_system_开发报告.md`

## 1. 复审结论

M00-M04 的总体方向符合主体设计思想：工程骨架没有偏离，SDK、CLI、Python Worker、Blueprint Graph、DAG Runtime、Cache、RunSnapshot 都应保留；当前真正需要加强的是把这些工程能力明确压到“被动声纳方程主链路”的固定契约上。

标准主链路应固定为：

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

这条主线意味着：模块既可以单独使用，也可以被 UI、SDK、CLI、Python Worker、TCP/UDP 实时输入或控制流节点编排；但所有入口都必须转译到统一数据契约，不能让任意 JSON、kwargs 或巨型 ParameterSet 代替主语义。

## 2. Findings

### P0-1：M00-M04 已经形成契约骨架，但还没有完整贯通声纳方程最小闭环

当前代码已经有 `SourceState`、`EnvironmentState`、`PropagationProduct`、`ReceiverState`、`SignalFrame`、`ProcessingResult`、Manifest、Graph、PinType 等核心部件，方向正确。

缺口是 M03/M04 仍停留在“表达和类型校验内核”，还没有以完整声纳方程链路作为默认 golden workflow：Source + Environment + TL + Noise/Reverberation + Receiver + Synthesis + Processing + Artifact。后续 M05 Graph Compiler 必须把这条链路作为第一批合法性校验样例，而不是只验证 DAG 或 JSON 结构正确。

### P0-2：TL 抽象方向正确，但后续必须禁止“冲激响应唯一论”

M01/M04 已经把 `PropagationProduct` 和 `PropagationProductType` 引入契约，这是正确方向。它允许射线模型、简正波、波数积分、抛物方程和 AI provider 以不同能力输出。

但后续实现必须明确：射线模型可提供 arrival/时延/冲激响应/相干与非相干声压；简正波、波数积分、PE 往往只提供声压、振速、传递函数或 TL 场。信号合成节点必须根据 capability 选择合成方法，不能默认所有 TL 都能生成相干时域波形。

### P0-3：DT 语义必须从接收机中拆出

主体思想中提到“接收机即 DT”，这需要在 agent 约束中纠偏。Receiver 是物理接收平台、阵列、传感器、姿态、运动、接收指向性、校准与自噪声层；DT 是 detection threshold，属于检测与判决层。

后续命名应使用：

| 语义 | 模块位置 |
| --- | --- |
| Receiver / Array | 物理接收、阵列几何、传感器响应、姿态与运动 |
| DI / Array Gain | 接收指向性、阵列增益、处理增益相关能力 |
| Detection / DT | 门限、判决、虚警概率、检测概率、事件输出 |

### P1-1：M01 环境契约方向正确，但动态环境还不够一等

`EnvironmentState` 已经不再只是 SSP + Bathymetry，这是符合主线的。但用户当前主体思想强调动态海面、海流、三维温盐深、地形数据、神经网络反演环境输入，这些仍需要在后续 M05/M10/M11/M12/M13 前继续强化为可声明、可缓存、可快照、可比较的契约字段或子契约。

建议后续新增或显式化：

- `DynamicSeaSurface`
- `OceanCurrentField`
- `TemperatureSalinityDepthField`
- `BathymetryTerrain`
- `SeabedGeoacousticModel`
- `BoundaryCondition`
- `EnvironmentUncertainty`
- `EnvironmentProvenance`

### P1-2：M02 Manifest 已有 DomainRole/Capability/InputMode，但 PhysicalAssumption 仍偏薄

Manifest 已能表达 domain_role、capability、input mode、streaming mode 和 physical assumption，说明插件边界开始贴合领域主线。

后续应让 `PhysicalAssumption` 能描述：

- 模型适用范围：频段、距离、水深、维度、边界条件。
- 运动与 Doppler 假设：静态、准静态、平台运动、宽带/窄带。
- 输出不确定度：是否提供 uncertainty、confidence、error bound。
- 相干性与统计假设：coherent、incoherent、energy-only。
- 环境依赖：需要哪些环境字段，是否允许 AI inversion 输入。

### P1-3：M04 PinType 是正确的内核起点，但尚未接入 Graph Compiler

M04 的 `PinType -> TypeRegistry -> TypeRelation -> ConversionRule -> TypeCheckResult` 是正确的下一步内核，不是“只写 JSON”。它已经开始表达 `DomainRole`、`PropagationProductType`、capability、signal domain、coherence、unit、coordinate、sampling 等约束。

下一步必须由 M05 把它接到 Graph 边校验：

```text
Graph Pin type_id
  -> TypeRegistry::find_type
  -> TypeRelation::check
  -> GraphCompiler diagnostic(node_id, pin_id, field_path, suggestion)
```

否则 M04 会停留在可用库，而不是工作流编译器的强约束。

### P1-4：数据来源多样性已经进入设计，但必须统一走 adapter/provider

离线文件、TCP、UDP、实时仿真、回放数据、神经网络反演、AI 信号处理都可以进入系统。这一判断合理。

但入口原则必须固定：外部数据先进入 `InputMode`、Adapter、Provider、Schema，再转译为固定契约。UI 可以暴露 C++/Python 编辑器或 Mapping Editor，但编辑器产物必须是“转译规则”，不能让 UI 绕过 Core Contract 直接给 Runtime 喂任意结构。

## 3. M00-M04 对照表

| 里程碑 | 符合度 | 判断 |
| --- | --- | --- |
| M00 基础设施 | 高 | 诊断、事件、缓存、资源安全、测试门禁可支撑后续领域契约；它本身不需要承载声学语义。 |
| M01 Core Datatypes | 中高 | 已建立 Source/Environment/Propagation/Receiver/Signal/Processing 基础契约；仍需强化动态环境、平台 3D 姿态与运动、AI provenance。 |
| M02 Schema/Manifest | 中高 | Manifest 方向正确；后续需扩展 physical assumptions、model validity、uncertainty、boundary conditions、capability granularity。 |
| M03 Blueprint Graph | 中 | Graph 作为表达层正确；后续必须补齐声纳方程最小闭环 fixture 和数据源/控制流元数据。 |
| M04 Pin Type System | 中高 | 类型内核方向正确；后续必须接入 M05 Compiler，并扩充 signal/propagation/synthesis 类型关系。 |

## 4. 写入 agent 的思想钢印

本次已将以下长期约束写入两个仓库的 `AGENTS.md`：

- 实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework\AGENTS.md`
- 文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs\AGENTS.md`

核心约束：

1. OpenOcean 是围绕被动声纳方程的低代码水声仿真与处理工作流系统。
2. SDK、CLI、Python Worker、Blueprint Graph、Runtime、Cache、Snapshot 是保留的工程骨架，但必须围绕固定领域契约工作。
3. `SL` 是 Source Level，不只是 transmitter；Source 是顶层契约。
4. `TL` 是 capability-bearing PropagationProduct，不绑定 Bellhop 或冲激响应。
5. Environment 是一等共享状态，覆盖动态海面、海流、三维温盐深、地形、海底、边界、时变、AI 反演来源。
6. Receiver 不是 DT；DT 属于后续检测判决层。
7. Noise 与 Reverberation 是独立 NL/RL 契约。
8. 外部输入必须经 InputMode/Adapter/Provider/Schema 转译到固定契约。
9. ParameterSet、metadata、kwargs、任意 JSON 只能作为扩展参数袋，不能替代主契约。
10. 后续 agent 修改 M00-M20 时，必须说明影响了哪一个声纳方程角色，以及单位、坐标、采样、能力、诊断、缓存、快照是否仍可审计。

## 5. 后续开发指令

下一步继续里程碑节点开发时，优先推进 M05 Graph Compiler，并以 M04 Pin Type System 作为强依赖：

1. 将 M03 Graph Pin 的 `type_id` 映射到 M04 `PinType::id`。
2. 编译 Graph 时逐边调用 `TypeRegistry::check_connection`。
3. 把类型错误回填为带 `node_id`、`pin_id`、`field_path`、`suggestion` 的结构化诊断。
4. 增加完整声纳方程最小链路 fixture：

```text
SourceState
  -> EnvironmentState
  -> PropagationProduct
  -> NoiseField / ReverberationField
  -> ReceiverState
  -> SynthesizedSignal / ArrayTimeSeries
  -> ProcessingResult
  -> ResultArtifact
```

5. 增加负向测试：缺少 impulse_response 却选择时域卷积、pressure_field 直接连到 impulse_response、Receiver 被误标为 Detector/DT、单位/坐标/采样不匹配、未声明实时输入模式却连接 TCP/UDP 数据源。

## 6. 结论

当前 M00-M04 不是“只有 JSON”，而是已经进入固定契约、图表达、类型内核的正确路径。问题在于声纳方程主链路还没有完全变成编译器和测试的默认事实。下一步 M05 必须把“领域链路合法性”提升到与 DAG 合法性同级，之后 M06 Runtime、M10 Cache、M11 RunSnapshot 才能真正围绕可复现的水声仿真工作流运行。
