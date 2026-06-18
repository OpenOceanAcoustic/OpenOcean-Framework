# M18 React Flow C++ Integration

## 1. 模块目标

将前端蓝图编辑器与 C++ Runner API 集成，形成低代码可视化体验。

本模块是 C++ First 架构的一部分，输出必须能够被后续 Agent、人工开发者、评审者和测试系统直接消费。文档中的类名、文件路径和验收标准应作为实现时的默认约束；如果代码库已有更成熟的局部约定，应在不破坏模块边界的前提下沿用。

## 2. 上游依赖

M03, M04, M17

Agent 开工前必须确认上游模块的公开头文件、测试夹具或 mock 已存在。如果上游尚未实现，可以先建立最小 mock，但 mock 必须位于测试或示例区域，不能污染正式 API。

## 3. 模块边界

### 3.1 本模块负责

前端保存 WorkflowSpec；类型校验由后端 Schema/Compiler 提供；前端只做即时体验和诊断展示。

### 3.2 本模块不负责

- 不实现与当前模块无关的 UI 细节。
- 不引入跨模块的大型重构。
- 不把临时测试代码放入公共头文件。
- 不绕过 Schema、类型系统、运行时或错误模型中的既定边界。

## 4. 建议文件拆分

- ui/src/components/*.tsx
- ui/src/api/*.ts
- ui/src/types/workflow.ts
- cpp/api server bridge

文件命名可以根据现有工程风格调整，但必须保持 include、src、tests 三类职责清晰。公共 API 放入 cpp/include/openocean，内部实现放入 cpp/src，测试放入 cpp/tests。

## 5. 关键类拆分

- ui::WorkflowEditor
- ui::NodePalette
- ui::InspectorPanel
- ui::GraphCanvas
- ui::RunPanel
- ui::DiagnosticPanel
- api::GraphService

每个公开类都需要明确：所有权、线程安全、异常策略、序列化策略、与插件 ABI 的关系。若类会被插件使用，必须避免暴露 STL ABI 不稳定细节到 C ABI 边界。

## 6. 数据契约与接口约束

前端保存 WorkflowSpec；类型校验由后端 Schema/Compiler 提供；前端只做即时体验和诊断展示。

接口输入必须具备可校验性。对于参数、Schema、Pin、ExecutionPlan、RunSnapshot 等核心对象，必须提供 round-trip 测试，保证保存后再加载不会丢失语义。

## 7. 实现步骤

1. 渲染节点库
1. 实现拖拽节点
1. 实现连线
1. 实现属性面板
1. 调 validate API
1. 显示诊断
1. 调 run API
1. 显示结果

实现时建议每完成一个步骤就补一个最小测试。不要等全部实现完成后再一次性补测试，因为该项目模块依赖深，后补测试很容易漏掉失败路径。

## 8. 失败模式

- 输入缺失或字段类型不匹配。
- 上游模块未实现或 mock 行为与真实接口不一致。
- 序列化 round-trip 后语义变化。
- 资源释放、取消、异常路径没有覆盖。
- 插件版本、Schema 版本或缓存指纹没有进入审计记录。

## 9. 测试矩阵

- 节点库加载
- 连线交互
- 参数编辑
- 错误定位
- 运行进度
- 移动端基础布局

测试命名建议使用 	est_<module>_<behavior> 形式。核心模块必须覆盖成功路径、失败路径、边界输入、空输入、重复调用和序列化场景。

## 10. 覆盖率要求

- 核心类和纯逻辑函数目标覆盖率：95%。
- 与外部进程、Python、UI、文件系统强相关的模块允许用 mock 和集成测试补足。
- 每个模块必须至少包含一个 smoke test。
- 任何影响 ABI、Schema、缓存、RunSnapshot 的变更必须包含回归测试。

## 11. 验收标准

- 用户能拖节点、连线、填参数、运行、查看错误和结果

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

前端复制后端类型规则会导致不一致。

评审时应优先看失败路径、所有权、线程安全、版本兼容、测试覆盖和跨模块耦合。任何为了快速通过测试而破坏公共接口边界的实现都应退回。

## 14. 2026-06-17 被动声纳方程契约补充

UI 节点库必须按声纳方程角色组织，而不是按底层 C++ 类或声场模型名称堆叠。

推荐节点分组：

- 数据源。
- 场景/环境。
- 声源/目标 SL。
- 传播/TL。
- 噪声/NL。
- 混响/RL。
- 接收机/阵列/DI。
- 信号合成。
- 信号处理。
- 检测/识别/反演。
- 结果输出。
- 控制流。

每个节点卡片应展示 DomainRole、输入输出 Pin 类型、Capability、offline/live/replay 支持、PhysicalAssumption、适用频带、维度、坐标系、是否可缓存、是否可流式运行。

前端只能展示后端返回的类型和诊断，不应复制 PinType、Capability 或物理假设规则。

## 15. 2026-06-18 固定数据契约与 SDK/UI 转译补充

UI 可以提供 C++/Python 编辑器模块，但定位必须是 Mapping/Adapter Editor，而不是核心契约定义器。

新增约束：

- UI 可编辑数据集字段映射、单位映射、坐标系映射、采样率映射和轻量转译脚本。
- UI 保存的是 `dataset_mapping_id`、`adapter_id`、脚本版本和预览结果；核心类型规则来自后端。
- UI 必须调用后端 validate/compile API 展示 Schema、PinType、Compiler 诊断。
- UI 不得让任意 JSON、Python dict 或 kwargs 绕过 SchemaValidator、TypeRegistry 和 GraphCompiler。
- UI 节点库展示的能力、物理假设、输入输出 Pin 类型必须来自 Manifest/Schema/PinType。
