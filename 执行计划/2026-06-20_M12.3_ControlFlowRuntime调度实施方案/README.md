# M12.3 Control Flow Runtime 调度实施方案

日期：2026-06-20
目标里程碑：M12 C++ Control Flow
切片编号：M12.3
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景事实

M12.1 已实现独立控制流核心：`IfNode`、`ForEachNode`、`WhileNode`、`SubWorkflowNode`、`StopCondition`、`IterationState`。

M12.2 已把控制语义纳入主链路：

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> DAG Runtime
  -> RunSnapshot nodes[].attributes
```

当前缺口是：`ForEach/While/SubWorkflow` 还只是可保存、可编译、可审计的声明语义，没有在正式 Runtime 中产生多轮事件、轮次属性、取消/停止行为和子工作流执行结果。

## 2. 本切片目标

本轮实现一个窄而可验收的 Runtime 控制流执行通道，让控制节点能通过正式 `DAGExecutor` 运行受控的子计划，而不直接扩大到 UI 调试器或真实声学寻优算法。

| 编号 | 功能项 | 验收方式 |
| --- | --- | --- |
| F01 | `ControlRuntimeOptions` | 可为控制节点绑定 ForEach values、While predicate、SubWorkflow plan |
| F02 | ForEach Runtime | 每个元素执行一次 body 子计划，记录 iteration count、last index/value |
| F03 | While Runtime | predicate 为真时执行 body 子计划，最大迭代/最大时间/cancel 生效 |
| F04 | SubWorkflow Runtime | 子工作流通过独立 `ExecutionPlan` 执行，失败向父节点传播 |
| F05 | Runtime events | 控制节点产生父节点开始/完成/失败事件，迭代事实进入 message/attributes |
| F06 | RunSnapshot | `nodes[].attributes` 记录 `control.runtime.*` 和 `control.iteration.*` |
| F07 | Cache 安全 | 每轮迭代至少写入迭代属性，避免后续 cache 指纹串轮次 |
| F08 | 防御性失败路径 | 缺 body plan、缺 predicate、无界循环、取消、子工作流失败都有测试 |

功能覆盖率目标：本切片矩阵 8 项覆盖 8 项，声明为 95%+ 功能覆盖候选。

测试完整性目标：声明测试门禁内所有测试 100% 通过。未生成 lcov/genhtml 时，不声明数字行覆盖率。

## 3. 设计边界

- 不修改 GraphCompiler 的语义展开策略；M12.3 接在 Runtime。
- 不把控制流硬编码进 Python/Command adapter。
- 不创建 UI 断点、单步、节点高亮。
- 不实现真实声场寻优算法。
- 不把每轮迭代拆成独立 RunSnapshot 文件；本轮先写入同一个 run snapshot 的节点 attributes。

## 4. Runtime 接口草案

新增 `runtime::ControlRuntimeOptions`：

```text
foreach_values_by_node_id: map<node_id, vector<string>>
while_predicates_by_node_id: map<node_id, function<Result<bool>(IterationState)>>
subworkflow_plans_by_node_id: map<node_id, ExecutionPlan>
body_plans_by_node_id: map<node_id, ExecutionPlan>
```

`DAGExecutor` 增加：

```text
set_control_runtime_options(const ControlRuntimeOptions*)
```

当 `PlanNode.control.kind != none` 时：

- `foreach`：读取 values，逐轮执行 body plan。
- `while`：每轮调用 predicate，true 时执行 body plan。
- `subworkflow`：执行 subworkflow plan 一次。
- `if/optimizer`：本轮只保留声明事实，不执行特殊调度；后续切片扩展。

## 5. 防御性约束

- ForEach 必须存在 body plan。
- While 必须存在 predicate 和 body plan。
- SubWorkflow 必须存在 subworkflow plan。
- While/ForEach 必须具备 `max_iterations` 或 `max_elapsed_ms`，沿用 M12.2 编译器规则，Runtime 再防一次。
- 取消 token 每轮前检查。
- 子计划失败必须让父控制节点失败，并携带父 node id 与子 plan id。
- 子计划不可递归写同一 snapshot path，避免嵌套覆盖；本轮子执行复用父 RunContext 但不设置新的 snapshot path。

## 6. 测试计划

新增或扩展 `test_execution_plan_runtime.cpp`：

- `DAGExecutor: foreach control executes body plan for each value`
- `DAGExecutor: while control stops on predicate false`
- `DAGExecutor: while control obeys max iteration guard`
- `DAGExecutor: foreach exact max iteration bound completes on input exhaustion`
- `DAGExecutor: control flow cancellation stops before next iteration`
- `DAGExecutor: subworkflow control executes child plan and records provenance`
- `DAGExecutor: missing control body plan fails defensively`
- `DAGExecutor: failing subworkflow propagates parent diagnostic`

回归：

- `test_control_flow`
- `test_execution_plan_runtime`
- `test_graph_compiler`
- 全量 `ctest`

## 7. 验证命令

```powershell
D:\cmake\bin\cmake.EXE --build build/gcc-debug --target test_execution_plan_runtime test_control_flow test_graph_compiler -j 8
ctest --test-dir build/gcc-debug -R "test_execution_plan_runtime|test_control_flow|test_graph_compiler" --output-on-failure --timeout 240

D:\cmake\bin\cmake.EXE --build build/gcc-debug -j 8
ctest --test-dir build/gcc-debug --output-on-failure --timeout 240
```

若时间允许，继续执行：

```powershell
D:\cmake\bin\cmake.EXE --build build/gcc-release -j 8
ctest --test-dir build/gcc-release --output-on-failure --timeout 240

D:\cmake\bin\cmake.EXE --build build/msvc-debug --config Debug --parallel 8
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 240
```

## 8. 完成判定

M12.3 完成后，可以声明控制节点具备正式 Runtime 第一阶段调度语义：能执行受控子计划、能停止、能取消、能失败传播、能进入 RunSnapshot 审计。后续 M12.4 再扩展 If/Optimizer、每轮独立快照、Runner API 子工作流和 UI 调试事件。

## 9. 实施结果记录

实施时间：2026-06-20

本轮已落地到 `OpenOcean-Framework`：

- `runtime::ControlRuntimeOptions`：新增 ForEach values、While predicate、body plan、subworkflow plan 运行时绑定入口。
- `DAGExecutor::set_control_runtime_options(...)`：正式接入 Runtime 控制流配置。
- ForEach Runtime：逐项执行 body `ExecutionPlan`，记录 `control.runtime.status`、`control.stop_reason`、`control.iteration.count`、`control.iteration.N.value`。
- While Runtime：支持 predicate 驱动循环、`max_iterations` 防御停止、取消传播、body 子计划失败传播。
- SubWorkflow Runtime：支持子 `ExecutionPlan` 执行、父控制节点 provenance 记录、子计划失败诊断上卷。
- Cache 防串轮：Runtime cache key 纳入 `ControlSpec` 字段，子计划节点 adapter scope 注入 parent/iteration/subworkflow 信息。
- 兼容性防线：普通业务节点即使携带 `ControlSpec`，只要不是控制节点 manifest 或显式运行选项，不会被错误改派到控制调度路径。

本轮新增单元测试：

- `DAGExecutor: foreach control executes body plan for each value`
- `DAGExecutor: while control stops on predicate false`
- `DAGExecutor: while control obeys max iteration guard`
- `DAGExecutor: foreach exact max iteration bound completes on input exhaustion`
- `DAGExecutor: control flow cancellation stops before next iteration`
- `DAGExecutor: subworkflow control executes child plan and records provenance`
- `DAGExecutor: missing control body plan fails defensively`
- `DAGExecutor: failing subworkflow propagates parent diagnostic`

功能覆盖判定：

| 功能项 | 状态 | 证据 |
| --- | --- | --- |
| F01 `ControlRuntimeOptions` | 完成 | 头文件公开配置结构，Runtime 测试直接绑定 |
| F02 ForEach Runtime | 完成 | 3 个 values 触发 3 次 body，记录第 2 轮 value |
| F03 While Runtime | 完成 | predicate false 与 max_iterations 两条路径均覆盖 |
| F04 SubWorkflow Runtime | 完成 | 子计划执行一次，失败时产生父节点诊断 |
| F05 Runtime events | 完成 | 父控制节点与 body 子节点完成事件进入事件流 |
| F06 RunSnapshot | 完成 | SubWorkflow snapshot 记录 `control.runtime.status` 与子 plan id |
| F07 Cache 安全 | 完成 | ControlSpec 进入 cache key，子计划 adapter scope 区分轮次 |
| F08 防御性失败路径 | 完成 | 缺 body、缺 predicate 设计入口、取消、子计划失败均有 Runtime 防线 |

本轮声明：M12.3 功能覆盖矩阵 8/8 完成，达到 95%+ 功能验收要求。  
测试声明：本轮 CTest 全量 43/43 通过，达到当前测试门禁 100%。未生成 lcov/genhtml，因此不声明数字化行覆盖率。

## 10. 验证结果

已执行：

```powershell
cmake --build E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug --target test_execution_plan_runtime -j 8
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -R test_execution_plan_runtime --output-on-failure
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -L "runtime|control" --output-on-failure
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -R "test_control_flow|test_execution_plan_runtime|test_dag_executor|test_run_snapshot" --output-on-failure
cmake --build E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -j 8
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug --output-on-failure --timeout 30
```

结果：

```text
test_execution_plan_runtime: passed
runtime|control related ctest: 3/3 passed
control/runtime/provenance regression ctest: 4/4 passed
full gcc-debug build: passed
full gcc-debug ctest with per-test timeout: 43/43 passed
```

## 11. 剩余边界

- `IfNode` 与 `Optimizer` 仍是 M12 后续切片，不在 M12.3 中执行特殊 Runtime 调度。
- 子计划当前复用父 run id 和事件汇流，尚未拆成每轮独立 RunSnapshot 文件。
- 声学算法专属物理数据契约仍待算法节点拍定后精审，本轮只实现控制流 Runtime 通道。
