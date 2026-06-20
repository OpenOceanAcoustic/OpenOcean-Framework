# M13 C++ Node Contract Interpreter

## 1. 模块目标

建立模型输出与算法输入之间的节点契约解释器，而不是把所有水声模型压成一个统一物理数据类。

不同传播模型、AI 模型、信号算法可以保留各自的数据产品形态。M13 首先统一的是解释规则：节点声明自己提供什么、需要什么、单位/坐标/采样/物理假设是什么、是否可转换、转换是否有损，以及不合法时如何给出结构化诊断。

本模块是 C++ First 架构的一部分，输出必须能够被后续 Agent、人工开发者、评审者和测试系统直接消费。文档中的类名、文件路径和验收标准应作为实现时的默认约束；如果代码库已有更成熟的局部约定，应在不破坏模块边界的前提下沿用。

## 2. 上游依赖

M01, M02, M04, M05, M07

Agent 开工前必须确认上游模块的公开头文件、测试夹具或 mock 已存在。如果上游尚未实现，可以先建立最小 mock，但 mock 必须位于测试或示例区域，不能污染正式 API。

## 3. 模块边界

### 3.1 本模块负责

- 定义节点输出的 `DataProductDescriptor`。
- 定义节点输入的 `InputRequirementDescriptor`。
- 解释 Manifest、Schema、PinType、Capability、PhysicalAssumption、Unit、Coordinate、Sampling 之间的关系。
- 校验模型输出是否满足算法输入。
- 规划可插入的 Adapter/Converter，并标记是否有损。
- 对无法连接的节点给出结构化诊断和可执行建议。

### 3.2 本模块不负责

- 不实现真实声场、传播、信号合成或检测算法。
- 不要求 Bellhop、RAM、Kraken、PE、AI provider 输出同一种物理数据结构。
- 不提前冻结 ArrivalSet、PressureField、TransferFunction 等专属字段的完整物理形态。
- 不把 TLField 当作可生成相干波形的万能输入。
- 不实现与当前模块无关的 UI 细节。
- 不引入跨模块的大型重构。
- 不把临时测试代码放入公共头文件。
- 不绕过 Schema、类型系统、运行时或错误模型中的既定边界。

## 4. 建议文件拆分

- cpp/include/openocean/contracts/data_product_descriptor.hpp
- cpp/include/openocean/contracts/input_requirement_descriptor.hpp
- cpp/include/openocean/contracts/node_contract_interpreter.hpp
- cpp/include/openocean/contracts/node_contract_validator.hpp
- cpp/include/openocean/contracts/conversion_rule.hpp
- cpp/src/contracts/*.cpp
- cpp/tests/unit/contracts/*.cpp

文件命名可以根据现有工程风格调整，但必须保持 include、src、tests 三类职责清晰。公共 API 放入 cpp/include/openocean，内部实现放入 cpp/src，测试放入 cpp/tests。

## 5. 关键类拆分

- contracts::DataProductDescriptor
- contracts::InputRequirementDescriptor
- contracts::CapabilitySet
- contracts::PhysicalAssumptionSet
- contracts::UnitConstraint
- contracts::CoordinateConstraint
- contracts::SamplingConstraint
- contracts::NodeContractInterpreter
- contracts::NodeContractValidator
- contracts::ConversionRule
- contracts::AdapterSuggestion
- contracts::ContractDiagnostic

每个公开类都需要明确：所有权、线程安全、异常策略、序列化策略、与插件 ABI 的关系。若类会被插件使用，必须避免暴露 STL ABI 不稳定细节到 C ABI 边界。

## 6. 数据契约与接口约束

M13 不定义一个统一物理本体。它定义节点契约解释层。

节点输出以 `DataProductDescriptor` 声明：

- 产品种类：arrival_set、pressure_field、transfer_function、tl_field、impulse_response、custom_artifact 等。
- 能力：相干相位、幅度、频域、时域、阵元采样、空间网格、统计能量级、粒子速度、不确定度。
- 约束：单位、坐标系、频率轴、时间轴、采样率、维度、参考声压、接收机几何依赖。
- 假设：2D/3D、远场/近场、窄带/宽带、稳态/瞬态、模型适用范围。
- 适配：可转换目标、转换节点、是否有损、是否需要人工确认。

节点输入以 `InputRequirementDescriptor` 声明：

- 必需能力、可选能力和禁止能力。
- 对单位、坐标、采样、相干性、接收机几何、信号域的要求。
- 是否允许有损转换。
- 缺能力时的诊断建议。

接口输入必须具备可校验性。对于参数、Schema、Pin、ExecutionPlan、RunSnapshot 等核心对象，必须提供 round-trip 测试，保证保存后再加载不会丢失语义。

## 7. 实现步骤

1. 定义 `DataProductDescriptor` 与 JSON round-trip。
2. 定义 `InputRequirementDescriptor` 与 JSON round-trip。
3. 实现 `NodeContractInterpreter`，从 Manifest/PinType/Capability 解释节点契约。
4. 实现 `NodeContractValidator`，判断 provide/require 是否直接兼容。
5. 实现 `ConversionRule` 与 `AdapterSuggestion`，表达可插入转换节点。
6. 实现有损转换标记和显式拒绝策略。
7. 写最小链路示例：模型节点输出多态 DataProduct，算法节点声明 Requirement，Compiler 得到通过、建议转换或拒绝诊断。

实现时建议每完成一个步骤就补一个最小测试。不要等全部实现完成后再一次性补测试，因为该项目模块依赖深，后补测试很容易漏掉失败路径。

## 8. 失败模式

- 输入缺失或字段类型不匹配。
- 上游模块未实现或 mock 行为与真实接口不一致。
- 序列化 round-trip 后语义变化。
- 资源释放、取消、异常路径没有覆盖。
- 插件版本、Schema 版本或缓存指纹没有进入审计记录。
- 节点声明的能力与实际输出不一致。
- 单位、坐标系、采样率或信号域不兼容。
- 有损转换未显式标记。
- `custom_artifact` 缺 schema、adapter 或可解释 metadata。
- `tl_field` 被错误连接到需要相干波形的算法。

## 9. 测试矩阵

- DataProductDescriptor round-trip。
- InputRequirementDescriptor round-trip。
- 能力完全匹配时通过。
- 缺 capability 时拒绝并给出诊断。
- 单位不兼容时拒绝。
- 坐标系不兼容时拒绝。
- 采样率不匹配时拒绝或建议 adapter。
- 可无损转换时给出 AdapterSuggestion。
- 有损转换未允许时拒绝。
- TLField 接入相干波形算法时拒绝。
- custom artifact 缺 schema/adapter 时拒绝。

测试命名建议使用 `test_<module>_<behavior>` 形式。核心模块必须覆盖成功路径、失败路径、边界输入、空输入、重复调用和序列化场景。

## 10. 覆盖率要求

- 核心类和纯逻辑函数目标覆盖率：95%。
- 与外部进程、Python、UI、文件系统强相关的模块允许用 mock 和集成测试补足。
- 每个模块必须至少包含一个 smoke test。
- 任何影响 ABI、Schema、缓存、RunSnapshot 的变更必须包含回归测试。

## 11. 验收标准

- Bellhop、RAM、Kraken、PE、AI provider 等异构模型输出可以被解释为 DataProductDescriptor。
- 算法节点可以声明 InputRequirementDescriptor。
- Compiler/Interpreter 能判断直接兼容、需要 adapter、有损转换需确认、物理非法四种结果。
- TLField only 不能静默进入相干波形合成路径。
- 缺 schema、缺 capability、单位/坐标/采样不匹配必须产生结构化诊断。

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

错误解释或错误转换会造成物理意义失真。M13 的核心风险不是“某个算法没实现”，而是把一个模型输出误解释成另一个算法可安全消费的输入。

评审时应优先看失败路径、所有权、线程安全、版本兼容、测试覆盖和跨模块耦合。任何为了快速通过测试而破坏公共接口边界的实现都应退回。

## 14. 2026-06-20 节点契约解释器决议

本模块原先计划从 “Channel Signal Chain” 扩展为 “Sonar Equation Signal Synthesis”。2026-06-20 讨论后调整：M13 当前不直接实现信号合成算法，也不冻结具体物理字段；先实现节点契约解释器和校验器。

原因：

- OpenOcean 不止接 Bellhop，还会接 RAM、Kraken、PE、自研模型、AI provider、文件回放和实验算法。
- 模型输出可能是 arrival、pressure、TL、transfer function、粒子速度、统计场、神经网络 artifact 或私有格式。
- 算法输入也不统一，有的要相干相位，有的只要能量级，有的依赖阵元几何，有的只处理频域。
- 因此不应设计一个万能物理数据契约，而应设计解释器：解释 provide/require、能力、单位、坐标、采样、物理假设和转换关系。

M13.0 的主线：

| 层 | 职责 |
| --- | --- |
| DataProductDescriptor | 节点输出声明自己是什么、有什么能力、有哪些约束和假设 |
| InputRequirementDescriptor | 节点输入声明自己需要什么、禁止什么、是否允许有损转换 |
| NodeContractInterpreter | 从 Manifest/Schema/PinType/Capability 解释节点契约 |
| NodeContractValidator | 校验连接是否合法 |
| Conversion Planner | 判断是否可插入 adapter/converter，并标明无损或有损 |
| Diagnostic | 对物理非法或信息不足的连接明确拒绝 |

M13.1 以后再根据已经解释过的契约实现具体适配，例如 ArrivalSet 到 impulse response、PressureField sampler、TransferFunction 频域处理或 energy-level synthesis。

禁止事项：

- 不做一个统一物理数据本体来吞掉所有模型输出。
- 不把具体算法输入字段提前固化成全局公共契约。
- 不要求所有声场模型都输出冲激响应。
- 不把 TLField 当作相干波形合成输入。
- 不把 Noise 与 Reverberation 合并成一个不可解释的噪声项。
- 不把 DOA、波束形成、匹配场放入接收机物理层；这些属于处理层。

## 15. 2026-06-21 Payload Schema 与 Adapter 一等模块决议

后续实施以 `执行计划/2026-06-21_M13_PayloadSchema与Adapter一等模块实施方案/README.md` 为准。

补充决议：

- 插件作者定义 payload schema；插件编辑器或 SDK 生成 payload interface、validator、serializer、UI 表单和测试样例。
- Runtime 跨节点只认 `ArtifactRef`、schema id/version、digest、producer、artifact URI 和审计事实。
- 插件间连接优先尝试 direct binding 和 declarative mapping，不应默认要求用户写代码 adapter。
- Adapter 是一等模块。官方 adapter、社区 adapter、vendor adapter 必须通过同一 registry 注册和执行。
- Core 不允许隐藏物理转换逻辑，也不允许针对官方算法写特殊分支。
- UI 字段值可以来自上游 artifact 字段、固定值、图参数、runtime 参数或 adapter 输出；这些绑定必须进入 ExecutionPlan、cache key 和 RunSnapshot。
