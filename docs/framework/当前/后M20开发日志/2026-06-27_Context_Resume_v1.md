# 2026-06-27 Context Resume v1

## Status

已实现并完成定向验收，待提交。

本切片承接 Context Lifecycle Pause v1，实现 snapshot/cache based resume：从 paused RunSnapshot 读取 checkpoint facts，将已完成节点作为 resume-completed nodes 注入 RunContext，Runtime 从 cache 恢复这些节点的输出并跳过执行，然后继续运行 pending nodes。

## Design Boundary

Resume v1 只做安全恢复边界：

- 使用 Runner/GraphCompiler/DAGExecutor 既有单一路径。
- 只从 `RunSnapshot` 读取 checkpoint facts。
- 已完成节点必须能从 runtime cache 恢复输出，恢复成功才允许 skip。
- `skipped_by_resume` 与 `skipped_by_cache` 分开审计。
- 不做 C++ 栈恢复、进程冻结恢复、运行中 DLL 替换或物理算法级 checkpoint。

## Code Facts

- `runtime::ResumeCheckpoint`
  - 位于 `RunContext`，记录 checkpoint id、source run id、source snapshot path、completed/pending node ids。
  - `RunContext::set_resume_checkpoint` 会去重并进入 `RunLifecycleState::kResuming`。

- `runtime::ExecutionResult`
  - 新增 `skipped_by_resume`。

- `runtime::ExecutionEvent`
  - 新增 `kTaskSkippedByResume`。

- `DAGExecutor`
  - 简化 DAG 路径支持 resume skip。
  - 正式 `ExecutionPlan` 路径要求 completed node 先从 runtime cache restore 成功，才发出 `kTaskSkippedByResume`。
  - 新 RunSnapshot 写入 `resume.enabled`、`resume.checkpoint_id`、`resume.source_run_id`、`resume.source_snapshot_path`、`resume.skipped_count`。

- `RunSnapshot`
  - `NodeExecutionRecord` 新增 `skipped_by_resume`，JSON round-trip 保留。
  - HTML report 显示 `skipped_by_resume` 状态。

- `Runner`
  - `RunnerRequest::resume_snapshot_path`。
  - `Runner::resume(request)` facade。
  - 防御校验 paused outcome、graph id、plan id、resumable flag、未知节点。

## Tests

新增/更新测试覆盖：

- `test_run_context`
  - resume checkpoint 设置、去重、查询、清理。
- `test_run_snapshot`
  - `kTaskSkippedByResume` 记录、JSON round-trip、不生成 cache record。
- `test_dag_executor`
  - 简化 DAG completed node skip。
- `test_runner_api`
  - paused run 写 snapshot/cache。
  - resume 从 paused snapshot + cache 恢复 completed source，继续执行 downstream adder。
  - 非 paused snapshot 被拒绝。

定向验收：

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_runner_api|test_run_snapshot|test_dag_executor|test_run_context|test_html_report|test_openocean_cli" --output-on-failure
```

当前结果：6/6 passed。

## Feature Coverage

本切片声明范围内功能覆盖 100%：

- paused RunSnapshot 读取：完成。
- resume checkpoint 注入：完成。
- completed node cache restore 后跳过：完成。
- pending node 继续执行：完成。
- resume/cache 区分审计：完成。
- Runner facade：完成。
- invalid resume 防御诊断：完成。

## Deferred

- CLI `resume` 命令暂不做；当前 CLI 只展示 `skipped_by_resume` 摘要字段。
- 长生命周期 Runner service/job manager 暂不做。
- 算法插件内部 checkpoint 暂不做，由 M20+N 插件自行声明能力后再接入。
