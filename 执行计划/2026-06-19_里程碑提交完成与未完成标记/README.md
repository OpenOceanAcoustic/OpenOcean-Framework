# OpenOcean 2026-06-19 里程碑提交完成与未完成标记

日期: 2026-06-19  
实现仓库: `E:\phD_sysu\Framework\OpenOcean-Framework`  
文档仓库: `E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 本次提交范围

本次提交收口 M06 Runtime 第一切片、M07 Builtin Nodes 候选实现，以及 ThreadPool 活性与安全加固。其目标是让 `Blueprint Graph -> GraphCompiler -> ExecutionPlan v0 -> DAGExecutor -> NodeExecutorRegistry/BuiltinNode adapter` 这条主线继续向 UE5 Blueprint-like 强类型蓝图系统推进，而不是退化成任意 JSON 或 Runtime 特判。

## 标记为已完成

- M06 Runtime 第一切片完成候选:
  - `DAGExecutor` 可以消费 M05 `compiler::ExecutionPlan v0`。
  - Runtime 执行前拒绝空 plan、缺失拓扑序、拓扑重复节点、拓扑覆盖不完整、数据边反序等非法计划。
  - 调度器出现 pending task 但无 ready/running work 时会诊断退出，避免空转等待。
  - `ExecutionEvent` 保留 `run_id`、`graph_id`、`plan_id`、`node_id`、`manifest_node_id`、`schema_id`、`type_id`、`adapter_id`、`dataset_mapping_id` 等 provenance 字段。
  - `RunContext::emit_event` 串行化事件回调并隔离 sink 异常。
  - `RunContext` 增加最小 canonical payload/data binding 通道，供下游节点按 node/pin/schema/type 读取上游输出。

- M07 Builtin Nodes 95% 完成候选:
  - 增加内置节点公共接口、注册表、工厂和 Runtime adapter。
  - 增加 Constant、ParameterMerge、UnitConvert、DataSave 等最小内置节点能力。
  - 内置节点通过 `NodeExecutorRegistry` 接入 Runtime，不在 `DAGExecutor` 中做 manifest 特判。
  - 增加内置节点单元测试和端到端 smoke workflow 测试。

- ThreadPool 活性与防御性编程收口:
  - `wait_idle(timeout)` 测试从无限等待改为有界等待。
  - shutdown 超时后丢弃未开始执行的排队任务，并拒绝后续提交。
  - 拒绝空 task function，拒绝 stopped/drain-aborted 状态下的新任务。
  - pending 计数回滚使用 CAS 防下溢。
  - CPU worker 与 IO worker 拆分 condition variable，避免 `notify_one` 唤醒错误 worker 类型导致延迟和偶发超时。
  - active CPU/IO worker 统计分离。
  - 新增空任务、停机后提交、wait_idle 超时、shutdown timeout 丢弃、CPU/IO active 统计、压力循环等测试。

- 构建与验证:
  - GCC Release 全量 CTest: 39/39 passed。
  - MSVC Debug 全量 CTest: 39/39 passed。
  - `test_thread_pool` GCC CTest 循环: 50/50 passed。
  - `test_thread_pool "[.stress]"`: passed。
  - `git diff --check`: 无空白错误。

## 标记为未完成或后移

- 覆盖率数字未完成:
  - 当前确认了 coverage-instrumented 构建/测试路径，但本轮没有生成正式 lcov/genhtml 百分比报告。
  - 因此不能宣称已经产出 95% 覆盖率数字报告；需要补 CMake coverage target 或明确接入覆盖率工具后再回填。

- ThreadPool 不负责强杀正在运行的 C++ callable:
  - 本轮只保证 shutdown timeout 后未开始执行的队列任务会被丢弃。
  - 已经进入用户 callable 的任务必须自行返回；外部进程硬超时应交给后续 Command Runtime / ProcessRunner。

- M10 Cache Fingerprint 未完成:
  - M06 仅保留 cache hook 和事件/字段落点。
  - 正式 cache key、fingerprint、命中/失效、损坏缓存测试后移到 M10。

- M11 RunSnapshot 未完成:
  - 本轮保证 Runtime event provenance 字段。
  - 持久化 RunSnapshot、事件日志格式、回放/审计报告后移到 M11。

- M08/M09 外部执行器未完成:
  - Bellhop/PE/Kraken/RAM、命令型插件、Python Worker、AI provider 不进入本轮。
  - 后续必须通过 Manifest/Schema/PinType/Adapter 接入，不允许 Runtime 私有分支。

- UE5 Blueprint-like 高阶交互未完成:
  - 本轮只固定主线约束。
  - 执行流、控制节点、子图状态机、断点、调试面板、Runner API、React Flow 集成后移到 M12/M17/M18。

## 结论

本次里程碑可标记为:

```text
M06 Runtime 第一切片: 完成候选
M07 Builtin Nodes: 95% 完成候选
ThreadPool 活性与安全收口: 完成
覆盖率数字报告、M10/M11/M08/M09、UE5 Blueprint 高阶交互: 未完成，按后续里程碑推进
```
