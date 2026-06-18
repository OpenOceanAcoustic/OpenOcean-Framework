# M04 C++ Pin Type System

## 1. 模块目标

建立强类型 Pin 系统，支持类型、单位、坐标系、时频域和能力约束校验。

本模块是 C++ First 架构的一部分，输出必须能够被后续 Agent、人工开发者、评审者和测试系统直接消费。文档中的类名、文件路径和验收标准应作为实现时的默认约束；如果代码库已有更成熟的局部约定，应在不破坏模块边界的前提下沿用。

## 2. 上游依赖

M01, M02, M03

Agent 开工前必须确认上游模块的公开头文件、测试夹具或 mock 已存在。如果上游尚未实现，可以先建立最小 mock，但 mock 必须位于测试或示例区域，不能污染正式 API。

## 3. 模块边界

### 3.1 本模块负责

Pin 类型不仅是 C++ 类型，还包括领域语义；所有隐式转换必须可解释，复杂转换必须通过显式转换节点完成。

### 3.2 本模块不负责

- 不实现与当前模块无关的 UI 细节。
- 不引入跨模块的大型重构。
- 不把临时测试代码放入公共头文件。
- 不绕过 Schema、类型系统、运行时或错误模型中的既定边界。

## 4. 建议文件拆分

- cpp/include/openocean/types/pin_type.hpp
- type_registry.hpp
- conversion_rule.hpp
- cpp/src/types/*.cpp
- cpp/tests/types/*.cpp

文件命名可以根据现有工程风格调整，但必须保持 include、src、tests 三类职责清晰。公共 API 放入 cpp/include/openocean，内部实现放入 cpp/src，测试放入 cpp/tests。

## 5. 关键类拆分

- types::PinType
- types::TypeId
- types::TypeRegistry
- types::TypeRelation
- types::UnitConstraint
- types::CapabilityConstraint
- types::ConversionRule
- types::TypeCheckResult

每个公开类都需要明确：所有权、线程安全、异常策略、序列化策略、与插件 ABI 的关系。若类会被插件使用，必须避免暴露 STL ABI 不稳定细节到 C ABI 边界。

## 6. 数据契约与接口约束

Pin 类型不仅是 C++ 类型，还包括领域语义；所有隐式转换必须可解释，复杂转换必须通过显式转换节点完成。

接口输入必须具备可校验性。对于参数、Schema、Pin、ExecutionPlan、RunSnapshot 等核心对象，必须提供 round-trip 测试，保证保存后再加载不会丢失语义。

## 7. 实现步骤

1. 定义基础类型
1. 定义领域类型
1. 建立 TypeRegistry
1. 建立可连接规则
1. 建立单位约束
1. 建立能力约束
1. 输出诊断建议

实现时建议每完成一个步骤就补一个最小测试。不要等全部实现完成后再一次性补测试，因为该项目模块依赖深，后补测试很容易漏掉失败路径。

## 8. 失败模式

- 输入缺失或字段类型不匹配。
- 上游模块未实现或 mock 行为与真实接口不一致。
- 序列化 round-trip 后语义变化。
- 资源释放、取消、异常路径没有覆盖。
- 插件版本、Schema 版本或缓存指纹没有进入审计记录。

## 9. 测试矩阵

- 同类型连接
- 单位不匹配
- ArrivalSet 到 PressureField 拒绝
- 显式转换通过
- 坐标系不匹配
- 能力缺失

测试命名建议使用 	est_<module>_<behavior> 形式。核心模块必须覆盖成功路径、失败路径、边界输入、空输入、重复调用和序列化场景。

## 10. 覆盖率要求

- 核心类和纯逻辑函数目标覆盖率：95%。
- 与外部进程、Python、UI、文件系统强相关的模块允许用 mock 和集成测试补足。
- 每个模块必须至少包含一个 smoke test。
- 任何影响 ABI、Schema、缓存、RunSnapshot 的变更必须包含回归测试。

## 11. 验收标准

- 错误连线能在编译前发现；诊断能告诉用户需要哪个转换节点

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

类型系统太宽会失去保护，太窄会让用户无法组合模型。

评审时应优先看失败路径、所有权、线程安全、版本兼容、测试覆盖和跨模块耦合。任何为了快速通过测试而破坏公共接口边界的实现都应退回。

## 14. 2026-06-17 被动声纳方程契约补充

PinType 必须具备声纳方程领域语义，而不是只校验 C++ 类型。

新增或预留的类型维度：

- `PinRole`：Source、Environment、Propagation、Noise、Reverberation、Receiver、Synthesis、Processing、Detection、Inversion。
- `PropagationProductType`：ArrivalSet、ImpulseResponse、PressureField、ParticleVelocityField、TransferFunction、TransmissionLossField。
- `SignalDomain`：time_domain、frequency_domain、baseband、passband、complex_envelope、array_timeseries、beam_domain、feature_stream、event_stream。
- `CoherenceMode`：coherent、incoherent、statistical。
- `SamplingConstraint`：sampling_rate、window、frame_size、time_reference。
- `CapabilityConstraint`：节点输入可要求上游具备特定 capability。

必须拒绝的典型错误：

- 只提供 `pressure_field` 的传播模型直接连接到要求 `impulse_response` 的时域卷积合成节点。
- `TLField only` 被当作相干波形合成输入。
- 接收机坐标系、声场坐标系、环境坐标系不一致但没有显式转换节点。
- `ReceiverState` 被错误连接到 `DetectorOutput` 或 `DT` 类型输入。

## 15. 2026-06-18 固定数据契约与 SDK/UI 转译补充

M04 必须把 Canonical Data Contract 作为 PinType 根，不得把开发者 C++ 类型名、Python 类名或任意 JSON shape 当作可连接类型。

新增约束：

- SDK 自定义类型必须先经 adapter/translator 转成 canonical contract，才能参与 PinType 校验。
- PinType 需要表达 `schema_id`、`contract_version`、capability、unit、coordinate frame、signal domain 和 sampling constraint。
- 简单安全转换可以作为隐式规则；复杂转换必须要求显式 conversion node 或 adapter node。
- TypeCheckResult 的诊断必须能指向 `node_id`、`pin_id`、`adapter_id` 或 `field_path`。
- UI 只能展示后端 TypeRegistry/Compiler 返回的结果，不得复制 PinType 规则。
