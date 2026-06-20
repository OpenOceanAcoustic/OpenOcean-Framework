# M12.2 Control Flow 编译与快照接入方案

日期：2026-06-20
目标里程碑：M12 C++ Control Flow
切片编号：M12.2
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景事实

M12 第一切片已完成独立控制流核心：`ControlValue`、`IterationState`、`StopCondition`、`IfNode`、`ForEachNode`、`WhileNode`、`SubWorkflowNode`，并通过 gcc-debug、gcc-release、msvc-debug 全量测试。

当前缺口是：控制流语义还停留在 C++ callable 层，尚未进入 OpenOcean 的主链路：

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> DAG Runtime
  -> ExecutionEvent / Cache / RunSnapshot
```

因此 M12.2 的目标不是扩展真实算法，而是把控制节点的声明事实稳定纳入 Graph、Plan 与 Snapshot。

## 2. 本切片目标

| 编号 | 工作项 | 验收方式 |
| --- | --- | --- |
| P01 | Blueprint `Node` 新增 `ControlSpec` | Graph JSON round-trip 保留控制语义 |
| P02 | ExecutionPlan `PlanNode` 新增 `ControlSpec` | Plan JSON round-trip 保留控制语义 |
| P03 | GraphCompiler 复制并校验控制语义 | 缺 stop guard、非法 subworkflow、非法 control kind 出诊断 |
| P04 | Runtime 自动快照写入 plan control attributes | RunSnapshot `nodes[].attributes` 可见 `control.*` facts |
| P05 | 保持 M12.1 控制核心独立 | 不让 control core 依赖 Runtime/Python/UI |
| P06 | 回归测试 | Blueprint、Compiler、Runtime snapshot、M12 单测全通过 |

功能覆盖率目标：本切片矩阵 6 项覆盖 6 项，声明为 95%+ 功能覆盖候选。

测试完整性目标：声明测试门禁内所有测试 100% 通过。未生成 lcov/genhtml 时，不声明数字行覆盖率。

## 3. 数据契约草案

新增 `blueprint::ControlSpec` 并复用到 `compiler::PlanNode`：

```text
kind: none | if | foreach | while | subworkflow | optimizer
version: uint32, default 1
max_iterations: uint64, optional
max_elapsed_ms: uint64, optional
subworkflow_id: string, optional
parameter_pin_id: string, optional
condition_pin_id: string, optional
body_entry_pin_id: string, optional
attributes: map<string,string>
```

防御性规则：

- `kind=none` 表示普通节点。
- `kind=while/foreach/optimizer` 必须具备 `max_iterations > 0` 或 `max_elapsed_ms > 0`。
- `kind=subworkflow` 必须具备非空 `subworkflow_id`。
- `kind=if` 建议具备 `condition_pin_id`，本切片先允许空值但记录诊断建议。
- `version` 必须大于 0。
- 不允许未知 `kind` 静默降级为普通节点。

## 4. RunSnapshot 映射

Runtime 在自动快照写出前，将 `PlanNode.control` 映射为节点 attributes：

- `control.kind`
- `control.version`
- `control.max_iterations`
- `control.max_elapsed_ms`
- `control.subworkflow_id`
- `control.parameter_pin_id`
- `control.condition_pin_id`
- `control.body_entry_pin_id`
- `control.attr.<key>`

这些 attributes 与 M09.4 的 adapter provenance attributes 共用同一个 `nodes[].attributes` 通道。

## 5. 非目标

- 不在本切片展开循环为多个 Runtime task。
- 不实现完整 Runner API 子工作流执行。
- 不实现 UI 断点、单步、可视化调试。
- 不实现真实声场寻优算法。
- 不拍定声学专属物理字段。

## 6. 测试计划

新增或扩展：

- `BlueprintGraph: control spec round-trip preserves UE5-like control semantics`
- `GraphCompiler: preserves control spec in ExecutionPlan`
- `GraphCompiler: rejects unbounded while control node`
- `GraphCompiler: rejects subworkflow control without subworkflow id`
- `DAGExecutor: RunSnapshot includes control attributes from ExecutionPlan`

回归：

- `test_control_flow`
- `test_blueprint_graph`
- `test_graph_compiler`
- `test_execution_plan_runtime`
- 全量 `ctest`

## 7. 验证命令

```powershell
D:\cmake\bin\cmake.EXE --preset gcc-debug
D:\cmake\bin\cmake.EXE --build build/gcc-debug --target test_blueprint_graph test_graph_compiler test_execution_plan_runtime test_control_flow -j 8
ctest --test-dir build/gcc-debug -R "test_blueprint_graph|test_graph_compiler|test_execution_plan_runtime|test_control_flow" --output-on-failure --timeout 240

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

M12.2 完成后，可以声明控制流语义已经进入 Graph/Compiler/Plan/Snapshot 的审计链路。后续 M12.3 才开始把 `ForEach`、`While`、`SubWorkflow` 从声明事实推进到正式 Runtime 调度/展开执行。

## 9. 实施结果回写

实施时间：2026-06-20
实现范围：M12.2 Control Flow 编译与快照接入

### 9.1 已完成

- `blueprint::Node` 新增 `ControlSpec control`。
- 新增 `ControlNodeKind`：`none/if/foreach/while/subworkflow/optimizer/unknown`。
- Blueprint Graph JSON round-trip 保留 control spec。
- `compiler::PlanNode` 新增 `blueprint::ControlSpec control`。
- ExecutionPlan JSON round-trip 保留 control spec。
- GraphCompiler 将 Blueprint control spec 复制到 PlanNode。
- GraphCompiler 新增控制流防御性校验：
  - `OO-COMPILER-CONTROL-001`：control version 必须大于 0。
  - `OO-COMPILER-CONTROL-002`：`foreach/while/optimizer` 必须具备 `max_iterations` 或 `max_elapsed_ms`。
  - `OO-COMPILER-CONTROL-003`：`subworkflow` 必须具备 `subworkflow_id`。
  - `OO-COMPILER-CONTROL-004`：拒绝未知 control kind。
- DAG Runtime 自动 RunSnapshot 写出前，将 PlanNode control spec 写入 `nodes[].attributes`：
  - `control.kind`
  - `control.version`
  - `control.max_iterations`
  - `control.max_elapsed_ms`
  - `control.subworkflow_id`
  - `control.parameter_pin_id`
  - `control.condition_pin_id`
  - `control.body_entry_pin_id`
  - `control.attr.<key>`

### 9.2 新增测试

- `BlueprintGraph: control spec round-trip preserves UE5-like control semantics`
- `GraphCompiler: preserves control spec in ExecutionPlan`
- `GraphCompiler: rejects unbounded while control node`
- `GraphCompiler: rejects subworkflow control without subworkflow id`
- `DAGExecutor: RunSnapshot includes control attributes from ExecutionPlan`

### 9.3 验证结果

已通过：

```powershell
D:\cmake\bin\cmake.EXE --build build/gcc-debug --target test_blueprint_graph test_graph_compiler test_execution_plan_runtime test_control_flow -j 8
ctest --test-dir build/gcc-debug -R "test_blueprint_graph|test_graph_compiler|test_execution_plan_runtime|test_control_flow" --output-on-failure --timeout 240 -V
# test_blueprint_graph: All tests passed (95 assertions in 7 test cases)
# test_graph_compiler: All tests passed (452 assertions in 12 test cases)
# test_control_flow: All tests passed (57 assertions in 11 test cases)
# test_execution_plan_runtime: All tests passed (268 assertions in 20 test cases)

D:\cmake\bin\cmake.EXE --build build/gcc-debug -j 8
ctest --test-dir build/gcc-debug --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 43

D:\cmake\bin\cmake.EXE --build build/gcc-release -j 8
ctest --test-dir build/gcc-release --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 43

D:\cmake\bin\cmake.EXE --build build/msvc-debug --config Debug --parallel 8
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 43
```

覆盖率说明：本机仍未安装 `lcov/genhtml`，未生成数字化 HTML 覆盖率报告；本轮只声明功能矩阵覆盖和声明门禁内测试 100% 通过。

### 9.4 当前未纳入

- 尚未把 `ForEach/While/SubWorkflow` 展开为 Runtime 多轮 task。
- 尚未实现每轮迭代独立 RunSnapshot 文件。
- 尚未接入 Runner API 子工作流执行器。
- 尚未实现 UI 断点、单步、节点状态可视化。
- 尚未进入 M13 声学信号链路或真实寻优算法。

### 9.5 收口结论

M12.2 已完成“控制语义进入 Graph/Compiler/Plan/Snapshot”的闭环。现在 OpenOcean 的控制节点不再只是 C++ callable，而是可以被 Blueprint 保存、被 GraphCompiler 校验、进入 ExecutionPlan，并在 Runtime 自动快照中留下 `control.*` 审计事实。

下一步建议进入 M12.3：实现控制流 Runtime 调度语义，使 `ForEach/While/SubWorkflow` 能在正式执行链路中产生每轮事件、每轮缓存键和每轮 RunSnapshot。
