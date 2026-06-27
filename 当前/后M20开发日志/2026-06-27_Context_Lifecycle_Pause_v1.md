# 2026-06-27 Context Lifecycle Pause v1

Current fact: code committed as `277871f`, docs committed as `512e6bf`; not pushed yet. Historical status text below is kept for traceability.

## Status

已实现并完成定向验收，待与本轮代码一起提交。

本切片把 OpenOcean 的运行上下文从单一 cancel/stop 语义补齐为：

```text
cooperative pause -> checkpoint facts -> snapshot/cache based resume boundary
```

v1 只实现安全的协作式暂停边界，不做线程冻结、进程冻结、栈帧恢复或运行中强制中断。

## Why

M00-M20 已经形成通用 UE5 Blueprint-like 仿真框架闭环；SDK、ProcessPool、ProtocolWorkerRuntime 开始支撑进程级插件和长任务插件。后续 M20+N 声学域会出现长时间声场计算、参数扫描、反演优化、批处理和 AI 处理。如果只有 cancel，用户只能放弃后重跑，成本过高。

Pause v1 的目标是给这些长任务建立统一生命周期边界：

- 已完成节点不重复执行。
- 未完成节点保留为 pending。
- RunSnapshot 明确记录 paused outcome 和 checkpoint facts。
- cancel 永远优先于 pause。

## Code Facts

新增/修改的核心代码：

- `cpp/include/openocean/concurrency/pause_token.hpp`
  - 新增 `PauseToken`、`PauseTokenSource`。
  - 支持 pause reason、resume request、checkpoint id。

- `cpp/include/openocean/runtime/run_context.hpp`
  - 新增 `RunLifecycleState`。
  - 新增 `request_pause`、`request_resume`、`pause_requested`、`pause_reason`、`mark_paused`、`pause_checkpoint_id`。
  - `request_cancel()` 会清除 pause 请求，保持 cancel 优先。

- `cpp/src/runtime/dag_executor.cpp`
  - 简化 DAG 和正式 `ExecutionPlan` 两条执行分支都接入 pause boundary。
  - pause 只在调度边界生效：初始 ready 任务前、当前 running 清零后、结果汇总前。
  - `ExecutionResult.paused` 计入 pending 节点数量；若最后一个节点请求 pause，则记录为 1 个 paused boundary。
  - `RunSnapshot` 写入 `lifecycle.state`、`lifecycle.pause.reason`、`checkpoint.id`、`checkpoint.resumable`、completed/pending 节点清单。

- `cpp/src/control/control_flow.cpp`
  - `ForEach`/`While` 在下一轮迭代边界响应 pause。
  - `cancel > pause > stop condition > normal scheduling`。

- `cpp/src/provenance/run_snapshot.cpp`
  - 新增 `RunOutcome::kPaused` 序列化、反序列化、事件记录。

- `cpp/src/base/status.cpp`
  - 新增 `ErrorCode::kPaused`，归类为 cooperative lifecycle/cancelled category。

## Runtime Semantics

允许暂停：

- DAGExecutor 调度下一批 ready nodes 之前。
- 节点完成之后、下游调度之前。
- `ForEach` 下一轮 item 之前。
- `While` 下一次 predicate 之前。
- 子 workflow 返回父 workflow 的边界。
- 进程型 worker 单次 request 完成之后。

不允许暂停：

- OS 线程中途挂起。
- 任意 C++ 调用栈中间恢复。
- 外部 command/Python/protocol worker 正在处理单次 request 时。
- cache 写入半完成状态。
- 运行中 DLL/进程替换。

## Snapshot Contract

Paused run 必须满足：

```text
metadata.outcome = "paused"
attributes["lifecycle.state"] = "paused"
attributes["lifecycle.pause.reason"] = <reason or paused>
attributes["checkpoint.id"] = <run.plan.pause>
attributes["checkpoint.resumable"] = "true"
attributes["checkpoint.completed_nodes"] = <stable comma-separated ids>
attributes["checkpoint.pending_nodes"] = <stable comma-separated ids>
```

v1 的 resume 是 checkpoint/cache/snapshot based resume boundary，不是栈恢复。后续 Runner/CLI 可以基于这些 facts 增加 `resume <snapshot.json>`，并通过 cache/已完成节点事实避免重复运行。

## Tests

新增/更新测试覆盖：

- `cpp/tests/unit/concurrency/test_pause_token.cpp`
- `cpp/tests/unit/runtime/test_run_context.cpp`
- `cpp/tests/unit/control/test_control_flow.cpp`
- `cpp/tests/unit/runtime/test_dag_executor.cpp`
- `cpp/tests/unit/runtime/test_execution_plan_runtime.cpp`
- `cpp/tests/unit/provenance/test_run_snapshot.cpp`
- `cpp/tests/unit/runtime/test_task.cpp`
- `cpp/tests/unit/base/test_status.cpp`

定向验收已通过：

```powershell
cmake --preset gcc-debug
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_pause_token|test_run_context|test_control_flow|test_dag_executor|test_execution_plan_runtime|test_run_snapshot|test_task|test_status" --output-on-failure
git diff --check
```

当前定向结果：8/8 passed。

## Feature Coverage

本切片声明范围内功能覆盖 100%：

- Pause token 状态传播：完成。
- RunContext pause/resume/cancel priority：完成。
- DAG scheduling boundary pause：完成。
- Control-flow iteration boundary pause：完成。
- Child workflow pause propagation：完成。
- RunSnapshot paused outcome/checkpoint attributes：完成。
- Status/Task/ExecutionEvent 枚举口径：完成。

## Deferred

- CLI `resume <snapshot.json>` 暂不做。
- Runner service/job manager 暂不做。
- 不做实时 UI 暂停正在运行的外部进程。
- 不做物理算法级 checkpoint；M20+N 插件可声明自身 cooperative checkpoint 能力。
