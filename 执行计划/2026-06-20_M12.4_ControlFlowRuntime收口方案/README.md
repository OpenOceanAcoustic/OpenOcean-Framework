# M12.4 Control Flow Runtime 收口方案

日期：2026-06-20
目标里程碑：M12 C++ Control Flow
切片编号：M12.4
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景事实

M12.1 已完成控制流核心：`IfNode`、`ForEachNode`、`WhileNode`、`SubWorkflowNode`、`StopCondition`、`IterationState`。

M12.2 已让 `ControlSpec` 进入：

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> RunSnapshot nodes[].attributes
```

M12.3 已让 `ForEach/While/SubWorkflow` 在正式 `DAGExecutor` 中执行受控子计划，并记录 `control.runtime.*` 与 `control.iteration.*` provenance。

M12.3 明确剩余边界：

- `IfNode` 与 `Optimizer` 仍未进入 Runtime 特殊调度。
- 子计划尚未拆成每轮独立 RunSnapshot 文件。
- Runner API 子工作流、UI 断点、单步调试仍未纳入。

## 2. 本切片目标

本轮目标是收口 M12 在 Runtime 层的控制节点闭环：补齐 `If` 控制节点运行语义，并为 `Optimizer` 建立明确的防御性占位，避免未知控制节点静默走普通 executor 或被错误认为完成。

| 编号 | 功能项 | 验收方式 |
| --- | --- | --- |
| F01 | `ControlRuntimeOptions` 扩展 If | 可按 node id 绑定 If condition、then plan、else plan |
| F02 | If true branch | condition 为 true 时只执行 then 子计划 |
| F03 | If false branch | condition 为 false 时只执行 else 子计划 |
| F04 | If provenance | 父控制节点记录 `control.branch.selected`、`control.runtime.status`、子 plan id |
| F05 | If 失败传播 | 分支子计划失败时父控制节点失败，并产生结构化诊断 |
| F06 | If 防御性负例 | 缺 condition、缺目标分支 plan 时拒绝运行 |
| F07 | Optimizer 安全占位 | `ControlOptimizer` 不允许静默成功，返回 `OO-RUNTIME-CONTROL-008` 诊断 |
| F08 | 回归兼容 | M12.3 ForEach/While/SubWorkflow、RunSnapshot、cache key 不回退 |

功能覆盖率目标：本切片矩阵 8 项覆盖 8 项，声明为 95%+ 功能覆盖候选。

测试完整性目标：声明测试门禁内所有测试 100% 通过。未生成 lcov/genhtml 时，不声明数字行覆盖率。

## 3. 设计边界

- 本轮仍在 `DAGExecutor` 层实现 Runtime 控制调度，不修改 GraphCompiler 展开策略。
- 本轮不实现真实寻优算法，不定义 optimizer objective/search space/result 的物理契约。
- 本轮不实现每轮独立 RunSnapshot 文件；继续把控制事实写入父 run snapshot 的节点 attributes。
- 本轮不实现 UI 断点、单步、节点高亮。
- 本轮不新增 Runner API；子计划仍通过 `ExecutionPlan` 和 `NodeExecutorRegistry` 执行。

## 4. Runtime 接口草案

扩展 `runtime::ControlRuntimeOptions`：

```text
if_conditions_by_node_id: map<node_id, bool>
if_then_plans_by_node_id: map<node_id, ExecutionPlan>
if_else_plans_by_node_id: map<node_id, ExecutionPlan>
```

执行语义：

- `kind=if` 且 condition 为 true：执行 then plan。
- `kind=if` 且 condition 为 false：执行 else plan。
- 缺 condition：失败，诊断 `OO-RUNTIME-CONTROL-009`。
- 缺目标分支 plan：失败，诊断 `OO-RUNTIME-CONTROL-010`。
- 分支子计划失败：父 if 节点失败，诊断 `OO-RUNTIME-CONTROL-006`。
- `kind=optimizer`：本轮返回明确不支持诊断 `OO-RUNTIME-CONTROL-008`，不静默成功。

## 5. 防御性约束

- 控制节点必须由 `Control*` manifest 或显式 `ControlRuntimeOptions` 激活，普通业务节点携带 `ControlSpec` 仍只作为 provenance 事实。
- If 子计划不共享 snapshot path，避免嵌套覆盖。
- If 子计划事件进入父事件流。
- If 分支选择必须写入 provenance，方便 UI/审计回放。
- Optimizer 必须失败得清楚，不能假装执行成功；真实 optimizer 留给声学目标函数和 M13/M17 后续契约。

## 6. 测试计划

扩展 `test_execution_plan_runtime.cpp`：

- `DAGExecutor: if control executes then branch when condition is true`
- `DAGExecutor: if control executes else branch when condition is false`
- `DAGExecutor: missing if condition fails defensively`
- `DAGExecutor: missing selected if branch plan fails defensively`
- `DAGExecutor: failing if branch propagates parent diagnostic`
- `DAGExecutor: optimizer control fails with explicit unsupported diagnostic`

回归：

- `test_control_flow`
- `test_execution_plan_runtime`
- `test_graph_compiler`
- `test_run_snapshot`
- 全量 `ctest`

## 7. 验证命令

```powershell
cmake --build E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug --target test_execution_plan_runtime -j 8
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -R test_execution_plan_runtime --output-on-failure --timeout 30

cmake --build E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -j 8
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug --output-on-failure --timeout 30
```

## 8. 完成判定

M12.4 完成后，M12 可标记为 Runtime 控制流收口候选：

```text
If / ForEach / While / SubWorkflow
  -> Graph/Plan 可保存
  -> Compiler 可校验
  -> Runtime 可执行或明确拒绝
  -> Cache/RunSnapshot 可审计
```

M12 后续若继续推进，应进入更高阶能力：真实 Optimizer、每轮独立 RunSnapshot、Runner API 子工作流、UI 调试事件和声纳方程寻优样例。

## 9. 实施结果

实施日期：2026-06-20

代码侧完成项：
- `runtime::ControlRuntimeOptions` 新增 If condition、then plan、else plan 绑定入口。
- `DAGExecutor` 新增 `ControlIf` Runtime 调度：按布尔 condition 只执行选中分支，并把 `control.branch.selected`、`control.branch.plan_id`、`control.condition.value` 写入 provenance。
- `DAGExecutor` 新增 If 防御性失败路径：缺 condition 返回 `OO-RUNTIME-CONTROL-009`，缺选中分支 plan 返回 `OO-RUNTIME-CONTROL-010`，分支子计划失败向父 If 节点传播 `OO-RUNTIME-CONTROL-006`。
- `DAGExecutor` 新增 `ControlOptimizer` 明确拒绝路径：当前切片不实现真实优化器，返回 `OO-RUNTIME-CONTROL-008`，避免静默成功或误走普通 executor。
- 保持 M12.3 `ForEach/While/SubWorkflow` Runtime 调度、事件流、RunSnapshot provenance、cache key 语义不回退。

新增单元测试：
- `DAGExecutor: if control executes then branch when condition is true`
- `DAGExecutor: if control executes else branch when condition is false`
- `DAGExecutor: missing if condition fails defensively`
- `DAGExecutor: missing selected if branch plan fails defensively`
- `DAGExecutor: failing if branch propagates parent diagnostic`
- `DAGExecutor: optimizer control fails with explicit unsupported diagnostic`

验收矩阵：
| 编号 | 状态 | 说明 |
| --- | --- | --- |
| F01 | 完成 | If Runtime options 已落地 |
| F02 | 完成 | true 分支只执行 then plan |
| F03 | 完成 | false 分支只执行 else plan |
| F04 | 完成 | If 父节点与子计划 provenance 已写入 |
| F05 | 完成 | 分支失败会让父 If 节点失败并产生结构化诊断 |
| F06 | 完成 | 缺 condition、缺目标分支 plan 均防御性失败 |
| F07 | 完成 | Optimizer 明确返回未实现诊断 |
| F08 | 完成 | 相关回归与全量 CTest 通过 |

实测命令：
```powershell
cmake --build E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug --target test_execution_plan_runtime -j 8
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -R test_execution_plan_runtime --output-on-failure --timeout 30
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -R "test_control_flow|test_execution_plan_runtime|test_graph_compiler|test_run_snapshot" --output-on-failure --timeout 30
cmake --build E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -j 8
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug --output-on-failure --timeout 30
git diff --check
```

实测结果：
- `test_execution_plan_runtime`：1/1 passed。
- M12 相关回归：4/4 passed。
- 全量 CTest：43/43 passed。
- `git diff --check`：无空白错误，仅 Windows 工作区 CRLF 提示。

覆盖率结论：
- 本切片功能矩阵 8/8 完成，可按 M12.4 功能覆盖率 95%+ 候选验收。
- 测试闸门内新增与回归测试 100% 通过。
- 本机仍未配置 `lcov/genhtml`，因此不声明数字化行覆盖率；若后续安装覆盖率工具，需要补跑覆盖率报告作为独立审计件。

未纳入本切片：
- 真实 Optimizer 搜索算法、目标函数与水声物理契约。
- 每轮独立 RunSnapshot 文件。
- Runner API 子工作流接口。
- UI 单步调试、断点、高亮事件。
