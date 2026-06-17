# M02 C++ Schema And Plugin Manifest

## 1. 模块目标

建立参数 Schema、节点 Schema 和插件 Manifest，让插件可以被发现、校验、展示和版本治理。

本模块是 C++ First 架构的一部分，输出必须能够被后续 Agent、人工开发者、评审者和测试系统直接消费。文档中的类名、文件路径和验收标准应作为实现时的默认约束；如果代码库已有更成熟的局部约定，应在不破坏模块边界的前提下沿用。

## 2. 上游依赖

M00, M01

Agent 开工前必须确认上游模块的公开头文件、测试夹具或 mock 已存在。如果上游尚未实现，可以先建立最小 mock，但 mock 必须位于测试或示例区域，不能污染正式 API。

## 3. 模块边界

### 3.1 本模块负责

Schema 描述数据结构，Manifest 描述插件包；二者不能混成一个对象；Manifest 必须声明 ABI、版本、节点、能力和运行时依赖。

### 3.2 本模块不负责

- 不实现与当前模块无关的 UI 细节。
- 不引入跨模块的大型重构。
- 不把临时测试代码放入公共头文件。
- 不绕过 Schema、类型系统、运行时或错误模型中的既定边界。

## 4. 建议文件拆分

- cpp/include/openocean/schema/schema.hpp
- validator.hpp
- registry.hpp
- cpp/include/openocean/plugin/manifest.hpp
- cpp/src/schema/*.cpp
- cpp/tests/schema/*.cpp
- schemas/*.json

文件命名可以根据现有工程风格调整，但必须保持 include、src、tests 三类职责清晰。公共 API 放入 cpp/include/openocean，内部实现放入 cpp/src，测试放入 cpp/tests。

## 5. 关键类拆分

- schema::Schema
- schema::Field
- schema::SchemaRegistry
- schema::SchemaValidator
- schema::ValidationResult
- plugin::PluginManifest
- plugin::NodeManifest
- plugin::Capability
- plugin::RuntimeRequirement

每个公开类都需要明确：所有权、线程安全、异常策略、序列化策略、与插件 ABI 的关系。若类会被插件使用，必须避免暴露 STL ABI 不稳定细节到 C ABI 边界。

## 6. 数据契约与接口约束

Schema 描述数据结构，Manifest 描述插件包；二者不能混成一个对象；Manifest 必须声明 ABI、版本、节点、能力和运行时依赖。

接口输入必须具备可校验性。对于参数、Schema、Pin、ExecutionPlan、RunSnapshot 等核心对象，必须提供 round-trip 测试，保证保存后再加载不会丢失语义。

## 7. 实现步骤

1. 定义 Schema JSON 格式
1. 定义 Manifest JSON 格式
1. 实现注册表
1. 实现字段路径校验
1. 实现版本兼容规则
1. 实现能力声明解析
1. 添加示例插件 manifest

实现时建议每完成一个步骤就补一个最小测试。不要等全部实现完成后再一次性补测试，因为该项目模块依赖深，后补测试很容易漏掉失败路径。

## 8. 失败模式

- 输入缺失或字段类型不匹配。
- 上游模块未实现或 mock 行为与真实接口不一致。
- 序列化 round-trip 后语义变化。
- 资源释放、取消、异常路径没有覆盖。
- 插件版本、Schema 版本或缓存指纹没有进入审计记录。

## 9. 测试矩阵

- 合法 Manifest
- 缺字段 Manifest
- Schema 类型错误
- 能力声明解析
- 版本不兼容
- 字段路径错误定位

测试命名建议使用 	est_<module>_<behavior> 形式。核心模块必须覆盖成功路径、失败路径、边界输入、空输入、重复调用和序列化场景。

## 10. 覆盖率要求

- 核心类和纯逻辑函数目标覆盖率：95%。
- 与外部进程、Python、UI、文件系统强相关的模块允许用 mock 和集成测试补足。
- 每个模块必须至少包含一个 smoke test。
- 任何影响 ABI、Schema、缓存、RunSnapshot 的变更必须包含回归测试。

## 11. 验收标准

- 仅凭 Manifest 可以生成 UI 节点库；Schema 错误能精确定位字段；插件版本进入缓存指纹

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

Schema 过早复杂化会拖慢实现；Manifest 不稳定会破坏插件生态。

评审时应优先看失败路径、所有权、线程安全、版本兼容、测试覆盖和跨模块耦合。任何为了快速通过测试而破坏公共接口边界的实现都应退回。

## 14. 2026-06-17 被动声纳方程契约补充

Manifest 必须支持水声领域节点的可发现、可校验和可组合。每个节点至少声明：

- `domain_role`
- `capabilities`
- `input_modes`
- `streaming_modes`
- `physical_assumptions`
- `model_validity`
- `uncertainty_output`

推荐 `domain_role` 枚举：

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

推荐 capability 命名：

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

`physical_assumptions` 必须能表达维度、时频域、相干性、几何坐标、频带、距离范围、Doppler 支持、边界条件和运动模型。
