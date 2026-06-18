# M03 C++ Blueprint Graph

## 1. 模块目标

实现类似 UE5 Blueprint 的用户图模型，支持数据流、执行流、事件、控制节点和子图。

本模块是 C++ First 架构的一部分，输出必须能够被后续 Agent、人工开发者、评审者和测试系统直接消费。文档中的类名、文件路径和验收标准应作为实现时的默认约束；如果代码库已有更成熟的局部约定，应在不破坏模块边界的前提下沿用。

## 2. 上游依赖

M01, M02

Agent 开工前必须确认上游模块的公开头文件、测试夹具或 mock 已存在。如果上游尚未实现，可以先建立最小 mock，但 mock 必须位于测试或示例区域，不能污染正式 API。

## 3. 模块边界

### 3.1 本模块负责

Blueprint Graph 是用户表达层，必须保留 UI 坐标和注释；Runtime 不直接执行 Graph，必须先编译为 ExecutionPlan。

### 3.2 本模块不负责

- 不实现与当前模块无关的 UI 细节。
- 不引入跨模块的大型重构。
- 不把临时测试代码放入公共头文件。
- 不绕过 Schema、类型系统、运行时或错误模型中的既定边界。

## 4. 建议文件拆分

- cpp/include/openocean/blueprint/graph.hpp
- node.hpp
- pin.hpp
- edge.hpp
- serializer.hpp
- cpp/src/blueprint/*.cpp
- cpp/tests/blueprint/*.cpp

文件命名可以根据现有工程风格调整，但必须保持 include、src、tests 三类职责清晰。公共 API 放入 cpp/include/openocean，内部实现放入 cpp/src，测试放入 cpp/tests。

## 5. 关键类拆分

- blueprint::Graph
- blueprint::Node
- blueprint::Pin
- blueprint::Edge
- blueprint::SubGraph
- blueprint::GraphMetadata
- blueprint::GraphSerializer

每个公开类都需要明确：所有权、线程安全、异常策略、序列化策略、与插件 ABI 的关系。若类会被插件使用，必须避免暴露 STL ABI 不稳定细节到 C ABI 边界。

## 6. 数据契约与接口约束

Blueprint Graph 是用户表达层，必须保留 UI 坐标和注释；Runtime 不直接执行 Graph，必须先编译为 ExecutionPlan。

接口输入必须具备可校验性。对于参数、Schema、Pin、ExecutionPlan、RunSnapshot 等核心对象，必须提供 round-trip 测试，保证保存后再加载不会丢失语义。

## 7. 实现步骤

1. 定义 Graph/Node/Pin ID
1. 支持 data edge 和 exec edge
1. 支持 node metadata
1. 支持 subgraph
1. 实现 JSON 保存加载
1. 实现图级增删改 API

实现时建议每完成一个步骤就补一个最小测试。不要等全部实现完成后再一次性补测试，因为该项目模块依赖深，后补测试很容易漏掉失败路径。

## 8. 失败模式

- 输入缺失或字段类型不匹配。
- 上游模块未实现或 mock 行为与真实接口不一致。
- 序列化 round-trip 后语义变化。
- 资源释放、取消、异常路径没有覆盖。
- 插件版本、Schema 版本或缓存指纹没有进入审计记录。

## 9. 测试矩阵

- 节点增删
- Pin 增删
- 连线 round trip
- 子图保存
- 重复 ID 检测
- 悬空边检测

测试命名建议使用 	est_<module>_<behavior> 形式。核心模块必须覆盖成功路径、失败路径、边界输入、空输入、重复调用和序列化场景。

## 10. 覆盖率要求

- 核心类和纯逻辑函数目标覆盖率：95%。
- 与外部进程、Python、UI、文件系统强相关的模块允许用 mock 和集成测试补足。
- 每个模块必须至少包含一个 smoke test。
- 任何影响 ABI、Schema、缓存、RunSnapshot 的变更必须包含回归测试。

## 11. 验收标准

- 可以保存、加载、编辑一个完整工作流；UI 能使用同一数据结构渲染蓝图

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

把 UI 状态和执行状态混在一起会让编译器复杂化。

评审时应优先看失败路径、所有权、线程安全、版本兼容、测试覆盖和跨模块耦合。任何为了快速通过测试而破坏公共接口边界的实现都应退回。

## 14. 2026-06-18 固定数据契约与 SDK/UI 转译补充

M03 必须按照 `执行计划/2026-06-18_固定数据契约与SDK_UI转译方案/README.md` 继续开发。

新增约束：

- Blueprint Graph 只保存用户表达层，不保存 Runtime 私有对象或 SDK 私有类型。
- Node 必须引用 `NodeManifest::id`；Pin 必须引用 schema id、pin id 和后续 M04 的 PinType 信息。
- Graph 可以预留 `adapter_id`、`dataset_mapping_id`、`contract_version`，供 SDK/UI 转译层使用。
- UI metadata、布局坐标、注释与 execution contract 必须分离保存。
- GraphSerializer round-trip 必须保留 adapter/mapping 引用，但不得把 adapter 脚本正文混入执行计划。

Agent 下一步实现 M03 时，优先建立这些字段的稳定模型和 JSON round-trip 测试。
