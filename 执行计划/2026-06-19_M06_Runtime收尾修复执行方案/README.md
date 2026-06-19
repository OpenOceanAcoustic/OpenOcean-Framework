# OpenOcean M06 Runtime 收尾修复执行方案

日期：2026-06-19
适用范围：M06 DAG Runtime 第一切片完成审计后的收尾修复
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景判断

M06 当前已经完成第一切片：`DAGExecutor` 可以消费 M05 `ExecutionPlan v0`，并通过 `NodeExecutorRegistry` 调用 mock runtime executor；`RunContext` 已具备最小 canonical 数据通道；`ExecutionEvent` 已携带 node/schema/type/adapter/mapping provenance 字段。

本轮审计结论是：第一切片可以继续推进，但不能直接宣布完整 M06 完成。必须先修复两个 P1 风险，再进入 Compiler -> Runtime 端到端集成和正式 CacheStore 对接。

## 2. 新增思想钢印：UE5 Blueprint 式使用目标

用户明确校准目标：OpenOcean 希望按照 UE5 Blueprint 类似的方式建造，而不只是 ComfyUI 式数据流。ComfyUI 可以作为早期 DAG 数据流体验参考，但长期目标是面向水声仿真、被动声纳方程和工程可复现实验的强类型蓝图系统。

这条目标进入长期 agent 约束后，应解释为：

- 用户主要通过可视化蓝图图组合工作流，而不是手写底层调度代码。
- 节点图必须可保存、可分享、可复现、可审计，并能被 UI、CLI、SDK 和后续 Runner API 共同消费。
- UI 只负责表达和交互体验；真正可执行语义必须经过 `Blueprint Graph -> GraphCompiler -> ExecutionPlan -> DAG Runtime`。
- 蓝图模型需要为数据流、执行流、事件、控制节点、子图、参数暴露、断点/调试、节点状态面板和运行期 provenance 留出结构位置。
- C++ 节点、Python 节点、命令行模型、AI provider、实时输入和离线文件都应作为带 Manifest、Schema、PinType、Capability 和 Adapter 的节点接入。
- 类似 UE5 Blueprint 的易用性不能牺牲 OpenOcean 的强契约：不能让任意 JSON、kwargs 或 UI 私有状态绕过 Schema、PinType、Compiler、Runtime、Cache 和 RunSnapshot。
- Runtime 事件是 UI 进度、CLI 订阅和 RunSnapshot 的共同事实源；UI 不拥有调度状态。

一句话钢印：

```text
OpenOcean 的用户体验目标是 UE5 Blueprint 式强类型低代码图系统；
OpenOcean 的工程边界必须是强契约、可编译、可运行、可缓存、可审计的水声工作流。
```

## 3. 本轮修复队列

| 优先级 | 问题 | 修复方案 | 状态 |
| --- | --- | --- | --- |
| P1 | 非法 `ExecutionPlan.topological_order` 可能让 Runtime 空转等待 | 执行前拒绝重复拓扑节点、拒绝数据边 source 出现在 target 之后，并增加调度器无 ready/no running 保护诊断 | 已执行 |
| P1 | `EventSink` 可能被并行 worker 线程同时调用 | 在 `RunContext::emit_event` 内串行化事件回调，并隔离 sink 异常，避免 UI/CLI/provenance 回调破坏调度线程 | 已执行 |
| P2 | 缺少真实 `GraphCompiler -> Runtime` 集成测试 | 用 M05 passive sonar fixture 编译出 `ExecutionPlan`，再交给 Runtime 执行 mock executor | 已执行 |
| P2 | cache 仍是 fake hook | 保留 M06 hook；正式 CacheStore/fingerprint 进入 M10 对接，不在本轮膨胀 | 待 M10 |
| P2 | pin 级 provenance 仍偏粗 | 维持节点级事件；pin 级失败、缓存和数据通道审计进入后续 Runtime/RunSnapshot 细化 | 待后续 |

## 4. 已执行代码修复

实现仓库修复范围：

- `cpp/src/runtime/dag_executor.cpp`
  - 新增 `OO-RUNTIME-PLAN-010`：拒绝 `topological_order` 重复节点。
  - 新增 `OO-RUNTIME-PLAN-011`：拒绝数据边 source 拓扑位置不早于 target。
  - 新增 `OO-RUNTIME-SCHEDULER-001`：调度器仍有 pending task 但没有 ready/running work 时，诊断退出，避免空转。
- `cpp/include/openocean/runtime/run_context.hpp`
  - `set_event_sink` 加锁更新。
  - `emit_event` 串行调用 sink，并吞掉 sink 异常以保护 Runtime 调度。
- `cpp/tests/unit/runtime/test_execution_plan_runtime.cpp`
  - 新增 `GraphCompiler -> ExecutionPlan v0 -> DAGExecutor` 端到端门禁。
  - 用 M05 passive sonar fixture 编译出 9 节点、8 边的 `ExecutionPlan`。
  - 通过 mock `NodeExecutorRegistry` 验证 canonical payload 依赖、最终 `ResultWriter` 完成、事件 provenance 携带 `run_id`、`graph_id`、`plan_id`、`manifest_node_id`、`adapter_id`、`dataset_mapping_id`、`schema_id` 和 `type_id`。
  - 覆盖重复拓扑节点。
  - 覆盖数据边反序拓扑。
  - 覆盖并行 Runtime 事件 sink 串行化。
- `cpp/src/core/registry/registry_snapshot.cpp`
  - coverage 全量门禁暴露 `PluginOverlay::find` 偶发查找抖动；改为用 map 自身 key 类型 `std::string` 查找，避免透明 hash 在插桩/工具链组合下出现边角行为。

## 5. 验收命令

已执行并通过：

```powershell
cmake --build --preset gcc-release
ctest --test-dir build/gcc-release -R "test_execution_plan_runtime|test_dag_executor|test_run_context" --output-on-failure --timeout 60
ctest --test-dir build/gcc-release -R "test_graph_compiler|test_execution_plan_runtime" --output-on-failure --timeout 60
ctest --test-dir build/gcc-release --output-on-failure --timeout 60
cmake --build --preset msvc-debug --config Debug
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 60
cmake --build --preset gcc-coverage
ctest --test-dir build/gcc-coverage --output-on-failure --timeout 600
```

结果：

- GCC Release 全量 CTest：38/38 通过。
- MSVC Debug 全量 CTest：38/38 通过。
- GCC coverage-instrumented 全量 CTest：38/38 通过。
- Runtime 定向测试：3/3 通过。
- Compiler/Runtime 端到端定向测试：2/2 通过。

覆盖率报告限制：

```powershell
cmake --build build/gcc-coverage --target coverage
```

结果：当前构建目录没有 `coverage` target，因此不能宣称已生成 95% 数字报告；只能确认 coverage-instrumented 构建与测试通过。后续需要补 `lcov/genhtml` 或恢复 CMake coverage target 后再生成百分比。

## 6. 下一步

本轮 P1 收尾和端到端执行门禁均已完成：

```text
M05 passive sonar fixture
  -> GraphCompiler
  -> ExecutionPlan v0
  -> M06 DAGExecutor
  -> mock NodeExecutorRegistry
  -> ExecutionEvent provenance assertions
```

因此当前可以把 M06 标记为 **Runtime 第一切片完成候选**。这不等于完整 M10 Cache、M11 RunSnapshot、M08 Command Runtime 或 M09 Python Worker 已完成。

根据当前模块顺序，下一步可进入 M07 Builtin Nodes，但进入 M07 前必须带着以下剩余约束：

- 内置节点必须走 Manifest、Schema、PinType、GraphCompiler、ExecutionPlan、DAGExecutor，不允许 Runtime 特殊分支。
- M07 的 smoke workflow 应复用本轮 `GraphCompiler -> Runtime` 门禁。
- 正式 CacheStore/fingerprint 仍归 M10；RunSnapshot 持久化仍归 M11。
- UE5 Blueprint-like 的执行流、控制节点、子图状态机和调试能力仍归 M12/M17 后续里程碑，不在 M07 内膨胀。
