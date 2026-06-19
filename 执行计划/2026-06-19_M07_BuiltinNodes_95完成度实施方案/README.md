# OpenOcean M07 Builtin Nodes 95% 完成度实施方案

日期：2026-06-19
适用范围：M07 C++ Builtin Nodes
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`
依据：

- `当前/智能体工作包/C++模块/M07_cpp_builtin_nodes.md`
- `执行计划/2026-06-18_防御性编程开发过程约束/README.md`
- `执行计划/2026-06-19_M06_Runtime收尾修复执行方案/README.md`

## 1. 责成目标

M07 的目标是提供最小但严肃的内置节点体系，让 OpenOcean 不依赖第三方插件也能完成参数、转换、读写和调试型 smoke workflow。

本方案责成 M07 达到 **95% 完成候选**，含义是：

- 内置节点公共接口、注册表、工厂、Manifest 声明和 Runtime adapter 完成。
- 第一批内置节点的成功路径、失败路径、边界输入和诊断全部有测试。
- 至少一个只使用内置节点的 workflow 经过 `Blueprint Graph -> GraphCompiler -> ExecutionPlan -> DAGExecutor` 跑通。
- 所有节点不得绕过 Manifest、Schema、PinType、GraphCompiler、ExecutionPlan 和 DAGExecutor。
- 覆盖率目标按 95% 执行；若本机仍没有 coverage report target，必须记录不可生成原因，并至少通过 coverage-instrumented 全量测试。

一句话约束：

```text
M07 不是 Runtime 特殊分支，也不是杂物工具层；
M07 是第一批可编译、可执行、可诊断、可审计的内置节点插件包。
```

## 2. 上游门禁

M07 开工前必须确认：

| 上游 | 必须事实 |
| --- | --- |
| M02 Manifest/Schema | 内置节点也必须有 Manifest/Schema 声明 |
| M03 Blueprint Graph | 节点、Pin、Edge、SubGraph、UI metadata 可 round-trip |
| M04 PinType | 内置节点输入输出必须引用 PinType，不使用私有 C++ 类型替代 |
| M05 GraphCompiler | 内置节点 workflow 必须能编译为 `ExecutionPlan v0` |
| M06 DAG Runtime | 内置节点通过 `NodeExecutorRegistry` 或等价 adapter 接入 Runtime |

若任何上游缺字段，优先补契约和测试，不允许在 M07 中用临时 JSON 或特殊分支绕过。

## 3. 必须完成的 95% 范围

### S1：内置节点公共接口

责成实现：

- `nodes::BuiltinNode`
- `nodes::NodeFactory`
- `nodes::BuiltinNodeRegistry`
- 将内置节点 executor 注册到 M06 `NodeExecutorRegistry` 的 adapter

接口必须说明：

- 节点 ID、manifest node id、schema id、pin id、type id 的来源。
- 输入 payload 的读取方式和缺失行为。
- 输出 payload 的写入方式。
- 失败如何回传到 Runtime 诊断。
- 是否线程安全、是否可复用、是否持有状态。

防御性测试：

- 空节点 ID 拒绝。
- 空 manifest node id 拒绝。
- 重复注册拒绝。
- 未知内置节点类型拒绝。
- 工厂创建失败必须有结构化诊断，不允许返回裸空指针后继续执行。

### S2：内置 Manifest / Schema / PinType 声明

责成实现：

- 内置节点 Manifest 声明。
- 内置节点需要的最小 Schema 声明。
- 内置节点需要的 PinType 声明。
- 示例 workflow 引用这些声明，而不是手写临时类型。

防御性测试：

- Manifest round-trip 不丢失节点、pin、schema、capability。
- 缺 schema id 拒绝。
- 缺 type id 拒绝。
- manifest node id 与 registry 不一致时拒绝。
- capability 或 DomainRole 不匹配时由 GraphCompiler 定位到 node/pin。

### S3：ConstantNode

职责：

- 产生固定 canonical payload。
- 用于 smoke workflow 的常量输入和参数起点。

防御性测试：

- 缺输出 pin 拒绝。
- 缺 schema/type 拒绝。
- 空 payload 的语义必须明确：允许空值时要有测试，不允许时必须诊断。
- 超过配置大小的 payload 拒绝或诊断，避免节点把任意大 JSON 当主契约。

### S4：ParameterMergeNode / ParameterMapNode

职责：

- 合并或映射参数对象。
- 只处理扩展参数袋，不替代 Source/Environment/Propagation/Receiver/Synthesis/Processing 主契约。

防御性测试：

- 缺必要输入拒绝。
- 重复 key 的策略必须明确：拒绝、覆盖或显式优先级，不允许静默随机覆盖。
- 非对象输入拒绝。
- 输出必须稳定排序或可稳定序列化，保证后续 fingerprint 可复现。

### S5：UnitConvertNode

职责：

- 做明确声明的单位转换。
- 只能处理已注册、可解释、无歧义的单位关系。

防御性测试：

- 未知单位拒绝。
- 不兼容维度拒绝。
- 缺单位字段拒绝。
- NaN/Inf 数值拒绝或按明确策略诊断。
- 转换结果 round-trip 或近似误差边界必须测试。

### S6：DataLoadNode / DataSaveNode

职责：

- 加载/保存最小 JSON 或二进制 payload，用于 smoke workflow 和调试。
- 文件输入必须通过 adapter/schema/mapping 进入 canonical contract。

防御性测试：

- 文件不存在诊断。
- 非法 JSON / wrong-shape JSON 诊断。
- 路径为空、目录路径、不可写路径诊断。
- 禁止路径穿越和意外覆盖，除非显式开启 overwrite。
- 大文件或超限 payload 必须拒绝或诊断。

### S7：内置节点 smoke workflow

责成实现一个只使用内置节点的最小 workflow：

```text
ConstantNode
  -> ParameterMapNode / ParameterMergeNode
  -> UnitConvertNode
  -> DataSaveNode
```

如果需要读回验证，可增加：

```text
DataLoadNode
  -> UnitConvertNode
  -> DataSaveNode
```

验收链路必须是：

```text
Builtin Manifest / Schema / PinType
  -> Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan v0
  -> DAGExecutor
  -> BuiltinNodeRegistry adapter
  -> ExecutionEvent provenance assertions
```

防御性测试：

- smoke workflow 成功路径。
- 缺节点 executor 时 Runtime 诊断。
- 缺输入 payload 时节点诊断。
- GraphCompiler 拒绝错误 pin/schema/type。
- Runtime 事件必须能定位到 node/schema/type/manifest/adapter/mapping。

## 4. 95% 完成候选退出标准

M07 可标记为 95% 完成候选，当且仅当：

1. S1-S7 全部完成。
2. 所有新增公共接口有单元测试。
3. 每个内置节点至少有一个成功路径和两个失败路径测试。
4. Manifest/Schema/PinType/Workflow/ExecutionPlan 关键对象有 round-trip 测试。
5. 内置节点 smoke workflow 通过 GraphCompiler 和 DAGExecutor 端到端执行。
6. 所有用户可见失败都有结构化诊断，至少包含 `code`、`message`，并按场景包含 `node_id`、`pin_id`、`field_path`、`suggestion`。
7. GCC Release、MSVC Debug、gcc-coverage instrumented CTest 全量通过。
8. 覆盖率报告生成或明确说明工具/target 缺失；不能生成数字报告时，不得宣称已达到 95% 数字覆盖率。

## 5. 禁止事项

M07 禁止：

- 在 `DAGExecutor` 里用 `if manifest_node_id == ...` 特判内置节点。
- 让内置节点直接消费 Blueprint Graph、UI metadata 或 SDK 私有对象。
- 用任意 JSON、kwargs 或大 `ParameterSet` 承载主语义契约。
- 绕过 Schema、PinType 或 GraphCompiler。
- 把真实 Bellhop/PE/Kraken/RAM/AI provider 混入 M07。
- 把 M10 cache fingerprint、M11 RunSnapshot 持久化、M12 控制流、M17 Runner API 提前塞进 M07。

## 6. 测试矩阵

| 测试组 | 必测内容 |
| --- | --- |
| `test_builtin_node_registry` | 注册、重复注册、未知节点、clear、线程安全 |
| `test_builtin_node_manifest` | Manifest/Schema/PinType round-trip 与缺字段诊断 |
| `test_constant_node` | 固定输出、缺输出 pin、空/超限 payload |
| `test_parameter_nodes` | merge/map 成功、缺输入、重复 key、wrong-shape |
| `test_unit_convert_node` | 成功转换、未知单位、不兼容维度、NaN/Inf |
| `test_data_io_nodes` | load/save 成功、坏 JSON、路径错误、overwrite 策略 |
| `test_builtin_nodes_runtime` | `GraphCompiler -> ExecutionPlan -> DAGExecutor` 端到端 smoke workflow |

## 7. 验收命令

必须执行：

```powershell
cmake --build --preset gcc-release
ctest --test-dir build/gcc-release -R "test_builtin|test_nodes|test_graph_compiler|test_execution_plan_runtime" --output-on-failure --timeout 120
ctest --test-dir build/gcc-release --output-on-failure --timeout 120
cmake --build --preset msvc-debug --config Debug
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 120
cmake --build --preset gcc-coverage
ctest --test-dir build/gcc-coverage --output-on-failure --timeout 600
```

可选但推荐：

```powershell
cmake --build build/gcc-coverage --target coverage
```

如果 `coverage` target 不存在，必须在交付报告中说明。

## 8. 与后续里程碑的边界

M07 完成后，才适合进入 M10/M11 或 M08/M09 的实际接入。

当前文档顺序允许：

```text
M07 Builtin Nodes
  -> M10 Cache Fingerprint
  -> M11 RunSnapshot
  -> M08 Command Runtime
  -> M09 Python Worker
```

UE5 Blueprint-like 的执行流、事件图、控制节点、子图状态机、断点和调试面板仍由 M12/M17/M18 承接。M07 只保留必要字段和事件，不实现完整蓝图脚本系统。

## 9. 完成报告必须包含

Agent 完成 M07 时必须报告：

1. 新增哪些防御性检查。
2. 新增哪些负例测试。
3. 哪些诊断包含 node/pin/field/suggestion。
4. 哪些对象完成 round-trip。
5. smoke workflow 的完整链路。
6. GCC/MSVC/coverage-instrumented 测试结果。
7. 覆盖率数字是否生成；若未生成，说明原因。
8. 仍未覆盖的边界和应移交给 M10/M11/M12/M17 的事项。
