# M12 Control Flow 第一切片实施方案

日期：2026-06-20
目标里程碑：M12 C++ Control Flow
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景事实

当前已完成 M10 Cache、M11 RunSnapshot、M08 Command Runtime、M09 Python Worker 及 M09.4 Python provenance 同步。按照 `当前/智能体工作包/C++模块/README.md` 的推荐顺序，M09 之后进入 M12，再进入 M13/M14 声学模型与信号链路。

M09.4 的收口结论已经明确：Python 节点在普通执行与 cache hit 路径下都能进入 RunSnapshot，因此可以支撑后续循环、参数扫描和子工作流中的每轮审计。M12 本轮不直接进入真实声学算法，而是先建立 UE5 Blueprint-like 控制节点的 C++ 核心。

## 2. 本切片目标

建立一个小而硬的控制流核心，让 Blueprint 层后续可以表达条件、循环、参数扫描和子工作流，并为每次迭代留下可审计事实。

| 编号 | 功能项 | 本轮目标 | 验收方式 |
| --- | --- | --- | --- |
| F01 | `IterationState` | 表达控制流运行状态、迭代计数、终止原因、属性事实 | 单元测试覆盖状态转换与属性写入 |
| F02 | `StopCondition` | 支持最大迭代、最大运行时间、取消 token | 正常停止、超限、取消负例测试 |
| F03 | `IfNode` | 根据布尔输入选择 then/else 分支 | true/false 分支测试 |
| F04 | `ForEachNode` | 对稳定参数列表逐项展开，记录索引和值 | 空列表、正常列表、取消测试 |
| F05 | `WhileNode` | 按 predicate/body 状态机运行，强制 stop guard | 正常停止、最大迭代保护、body 失败测试 |
| F06 | `SubWorkflowNode` | 用最小公共接口包装子工作流执行结果 | 输入输出 round-trip 与失败传播测试 |
| F07 | provenance facts | 每轮迭代记录 node id、iteration、stop reason、elapsed facts | 通过 `IterationState` 公共 API 检查 |
| F08 | 防御性诊断 | 所有用户可触发失败返回 `Status`/`Result`，不抛未捕获异常 | malformed/empty/duplicate/limit 负例测试 |

功能覆盖率目标：本切片矩阵 8 项覆盖 8 项，声明为 95%+ 功能覆盖候选。真实 UI 状态事件、Compiler 展开、完整 Runtime 集成不在本切片内。

测试完整性目标：声明测试门禁内所有测试必须 100% 通过。没有 lcov/genhtml 数字报告时，不声明数字行覆盖率。

## 3. 设计边界

- 新增公共 API 位于 `cpp/include/openocean/control/`。
- 实现位于 `cpp/src/control/`。
- 测试位于 `cpp/tests/unit/control/`。
- 控制流核心不依赖 Python、Command Runtime 或 UI。
- 本轮不修改 Blueprint schema，不扩展 GraphCompiler，不直接执行真实声学模型。
- 子工作流先以可测试的 C++ callable 接口表达，后续再接正式 ExecutionPlan/Runner API。
- 所有循环必须具备最大迭代或等价停止保护，不能允许无界循环。

## 4. UE5 Blueprint-like 主线校准

本轮 M12 是从纯数据流 DAG 走向 UE5 Blueprint-like 的第一步，补的是 execution/control semantics，而不是 ComfyUI 式单纯节点数据流。

保留主链路：

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> DAG Runtime
  -> ExecutionEvent / Cache / RunSnapshot
```

本切片先给后续 Compiler/Runtime 提供可复用控制语义：条件分支、循环、参数扫描、子图封装、停止原因和迭代事实。

## 5. 防御性编程约束

- 拒绝空 node id、负数/零语义不合法的限制值、无 stop guard 的 while。
- `ForEachNode` 必须对空输入给出明确完成状态。
- `WhileNode` 必须在 predicate/body 失败时停止并返回结构化错误。
- 取消 token 必须优先于继续迭代。
- 时间限制必须基于单调时钟，不依赖系统时间回拨。
- 子工作流失败必须携带 workflow id 和节点上下文。
- 所有公开结果必须可通过 `Status`/`Result` 判断，不让异常成为正常控制路径。

## 6. 测试计划

优先新增 `test_control_flow.cpp`：

- `IfNode: chooses true and false branches`
- `ForEachNode: visits values in stable order`
- `ForEachNode: empty input completes without body call`
- `ForEachNode: cancellation stops before next item`
- `WhileNode: runs until predicate stops`
- `WhileNode: max iteration guard prevents infinite loops`
- `WhileNode: body failure propagates diagnostic status`
- `StopCondition: max elapsed stops long running loop`
- `SubWorkflowNode: returns outputs and records provenance`
- `SubWorkflowNode: failure carries workflow context`

相关回归：

- `test_run_snapshot`
- `test_execution_plan_runtime`
- 全量 `ctest`

## 7. 验证命令

```powershell
D:\cmake\bin\cmake.EXE --build build/gcc-debug --target test_control_flow -j 8
ctest --test-dir build/gcc-debug -R "test_control_flow" --output-on-failure --timeout 240

D:\cmake\bin\cmake.EXE --build build/gcc-debug -j 8
ctest --test-dir build/gcc-debug --output-on-failure --timeout 240
```

若时间允许，继续执行：

```powershell
D:\cmake\bin\cmake.EXE --build build/gcc-release -j 8
ctest --test-dir build/gcc-release --output-on-failure --timeout 240
```

## 8. 本轮不纳入

- 不实现 UI 节点面板、断点、单步调试。
- 不把控制流写进 Blueprint Graph schema。
- 不把子工作流接入完整 Runner API。
- 不实现真实声场寻优算法。
- 不拍定专属物理数据字段。

## 9. 完成判定

本轮完成后，M12 可以标记为控制流核心第一切片完成候选。后续 M12.2 应把这些语义接入 Blueprint/Compiler/Runtime，使 `ForEach`、`While`、`SubWorkflow` 从纯 C++ callable 进入正式 ExecutionPlan 与 RunSnapshot 自动快照链路。

## 10. 实施结果回写

实施时间：2026-06-20
实现范围：M12 Control Flow 核心第一切片

### 10.1 已完成

- 新增 `cpp/include/openocean/control/control_flow.hpp`。
- 新增 `cpp/src/control/control_flow.cpp`。
- 新增 `cpp/tests/unit/control/test_control_flow.cpp`。
- 实现 `ControlValue` 与 `ControlMap` 标量数据契约，并提供 JSON round-trip。
- 实现 `IterationState`，记录 node id、迭代计数、停止原因、elapsed 与 attributes。
- 实现 `StopCondition`，覆盖最大迭代、最大运行时间、取消 token。
- 实现 `IfNode`，支持 then/else 分支 callable。
- 实现 `ForEachNode`，支持稳定顺序参数扫描、空输入完成、取消中断、输出收集。
- 实现 `WhileNode`，支持 predicate/body 状态机、最大迭代保护、body/predicate 失败传播。
- 实现 `SubWorkflowNode`，支持最小子工作流 callable、输入输出、workflow id provenance 与失败上下文。

### 10.2 防御性检查

- 空 node id 拒绝执行。
- 空 handler 拒绝执行。
- `max_iterations == 0` 拒绝执行。
- `max_elapsed <= 0` 拒绝执行。
- `WhileNode` 默认自带有限最大迭代 guard。
- 取消 token 在下一轮迭代前优先停止。
- 子工作流失败会携带 `node_id` 与 `field_path=subworkflow:<workflow_id>`。
- body/predicate/branch 失败会包装为 control 模块上下文 `Status`。
- `ControlMap` JSON 只接受 object，`ControlValue` JSON 只接受 scalar。

### 10.3 新增测试

- `IfNode: chooses true and false branches`
- `ForEachNode: visits values in stable order`
- `ForEachNode: empty input completes without body call`
- `ForEachNode: cancellation stops before next item`
- `WhileNode: runs until predicate stops`
- `WhileNode: max iteration guard prevents infinite loops`
- `WhileNode: body failure propagates diagnostic status`
- `StopCondition: max elapsed stops long running loop`
- `SubWorkflowNode: returns outputs and records provenance`
- `SubWorkflowNode: failure carries workflow context`
- `ControlValue: maps round trip through JSON preserving scalar types`

### 10.4 验证结果

已通过：

```powershell
D:\cmake\bin\cmake.EXE --preset gcc-debug
D:\cmake\bin\cmake.EXE --build build/gcc-debug --target test_control_flow -j 8
ctest --test-dir build/gcc-debug -R "test_control_flow" --output-on-failure --timeout 240 -V
# test_control_flow: All tests passed (57 assertions in 11 test cases)

D:\cmake\bin\cmake.EXE --build build/gcc-debug -j 8
ctest --test-dir build/gcc-debug --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 43

D:\cmake\bin\cmake.EXE --preset gcc-release
D:\cmake\bin\cmake.EXE --build build/gcc-release -j 8
ctest --test-dir build/gcc-release --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 43

D:\cmake\bin\cmake.EXE --preset msvc-debug
D:\cmake\bin\cmake.EXE --build build/msvc-debug --config Debug --parallel 8
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 43
```

覆盖率说明：本机仍未安装 `lcov/genhtml`，未生成数字化 HTML 覆盖率报告；本轮只声明功能矩阵覆盖和声明门禁内测试 100% 通过。

### 10.5 当前未纳入

- 尚未把控制流节点写入 Blueprint Graph schema。
- 尚未把控制流展开或编译到正式 `ExecutionPlan`。
- 尚未把每轮迭代自动落入 `RunSnapshot` 文件。
- 尚未实现 UI 状态事件、断点、单步调试。
- 尚未进入 M13 声学信号链路或真实寻优算法。

### 10.6 收口结论

M12 第一切片已经具备控制流核心候选能力：条件分支、参数扫描、while guard、取消、子工作流包装、失败上下文和标量 round-trip。它符合 UE5 Blueprint-like 主线中的控制节点基础语义，但还不是完整 Blueprint/Compiler/Runtime 集成。下一步应进入 M12.2：把这些控制语义接入 Blueprint Graph、GraphCompiler、ExecutionPlan 与 RunSnapshot 每轮审计链路。
