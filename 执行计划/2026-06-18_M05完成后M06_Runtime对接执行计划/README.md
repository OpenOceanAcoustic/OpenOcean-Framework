# OpenOcean 2026-06-18 M05 完成后 M06 Runtime 对接执行计划

日期：2026-06-18  
适用范围：M05 Graph Compiler 完成后，M06 DAG Runtime 对接正式 `ExecutionPlan v0`  
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`  
前置依据：
- `代码评审/2026-06-18/M05_graph_compiler_开发报告.md`
- `代码评审/2026-06-18/M00-M04_被动声纳方程主线复审与agent思想钢印.md`
- `测试/2026-06-18_M00-M05_宽量测试可视化报告/index.html`
- `当前/智能体工作包/C++模块/M06_cpp_dag_runtime.md`

## 1. 当前判断

M05 Graph Compiler 已经把 M03 Blueprint Graph 与 M04 PinType 内核接通，并能输出 `ExecutionPlan v0`。当前 M01-M05 的核心价值已经从“有一堆 JSON/类型对象”推进到：

```text
Graph
  -> PinType / Capability / DomainRole 校验
  -> Sonar Equation Role Order 校验
  -> Topological Order
  -> ExecutionPlan v0
```

因此下一步不应继续在 Graph 层堆表达能力，也不应绕过 Compiler 直接执行 Blueprint Graph。下一步必须进入 M06，让 Runtime 消费 M05 的正式 `ExecutionPlan`。

## 2. 下一步目标

目标：让 M06 DAG Runtime 从测试用 `SimpleExecutionPlan` 过渡到可执行 M05 `ExecutionPlan v0`。

最小闭环：

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan v0
  -> DAG Runtime adapter
  -> Task execution events
  -> Structured diagnostics
```

这一步仍然不要求接入真实声学算法。节点执行可以使用 mock executor，但必须走正式 `ExecutionPlan`，并保留 node/schema/type/adapter 等契约信息。

## 3. 必须保留的边界

- Runtime 不直接执行 Blueprint Graph。
- Runtime 不读取 UI metadata 作为执行语义。
- Runtime 不接收开发者 C++ 私有类型或 Python 私有对象。
- Runtime 执行入口必须是 M05 `ExecutionPlan` 或由它转换出的内部调度结构。
- `SimpleExecutionPlan` 可以保留为测试兼容层，但不能继续作为主里程碑输入。
- 节点执行可以 mock，但 mock 也必须按 `node_id` / `manifest_node_id` 注册和查找。
- Runtime 事件必须携带可追踪上下文，至少包含 `node_id`；后续扩展 `schema_id`、`type_id`、`adapter_id`。

## 4. 实施切片

### S1：ExecutionPlan Runtime Adapter

目标：新增适配层，把 M05 `ExecutionPlan` 转为 Runtime 可调度任务列表。

建议文件：

- `cpp/include/openocean/runtime/execution_plan_adapter.hpp`
- `cpp/src/runtime/execution_plan_adapter.cpp`
- `cpp/tests/unit/runtime/test_execution_plan_adapter.cpp`

输入：

- `compiler::ExecutionPlan`

输出：

- Runtime 内部可执行 DAG 描述。
- 或临时转换为现有 `SimpleExecutionPlan`，但转换逻辑必须独立封装，不能散落在测试里。

验收：

- 空 plan 被拒绝。
- plan 缺少 `topological_order` 被拒绝。
- plan 引用不存在 node 被拒绝。
- plan edge 引用不存在 node/pin 被拒绝。
- 正常 plan 能得到稳定拓扑顺序。

### S2：Node Executor Registry

目标：Runtime 不能硬编码节点逻辑，需要通过 executor registry 找到节点执行器。

建议接口：

```text
NodeExecutorRegistry
  register_executor(manifest_node_id, executor)
  find_executor(manifest_node_id)
```

验收：

- 缺 executor 时拒绝执行并输出结构化诊断。
- 重复注册 executor 被拒绝。
- executor 抛异常时 Runtime 捕获并产生 Failed 事件。

### S3：Runtime Execute ExecutionPlan

目标：新增正式执行入口，接收 `compiler::ExecutionPlan`。

建议接口：

```text
DAGExecutor::execute(const compiler::ExecutionPlan&, RunContext&)
```

如果为降低风险先不直接改 `DAGExecutor`，可新增：

```text
ExecutionPlanRunner
```

但最终方向必须是 Runtime 能消费 M05 `ExecutionPlan`。

验收：

- 完整 M05 passive sonar mock plan 可以按拓扑顺序执行。
- 每个 node 发出 Started / Completed 事件。
- 某个 node 失败时，后续依赖节点不执行，并发出 Failed / Skipped 事件。
- cancellation 被触发时，剩余节点不执行，并发出 Cancelled 事件。

### S4：诊断与事件上下文补齐

目标：把 M05 的可定位诊断上下文延续到 Runtime。

事件至少包含：

- `run_id`
- `node_id`
- `manifest_node_id`
- `event_type`
- `message`

后续建议扩展：

- `schema_id`
- `type_id`
- `adapter_id`
- `dataset_mapping_id`
- `fingerprint`

验收：

- 失败事件能定位 node。
- 缺 executor 诊断能定位 node/manifest。
- cancellation 事件能区分主动取消与依赖失败跳过。

### S5：M05 -> M06 集成测试

目标：用 M05 GraphCompiler 生成的 plan 作为 M06 测试输入，而不是手写 Runtime-only plan。

测试链路：

```text
SourceState
  -> EnvironmentState
  -> PropagationProduct
  -> NoiseField / ReverberationField
  -> ReceiverState
  -> ArrayTimeSeries
  -> ProcessingResult
  -> ResultArtifact / Sink
```

验收：

- GraphCompiler 编译通过。
- ExecutionPlan round-trip 后仍可执行。
- Runtime 按拓扑顺序执行 mock executor。
- 事件数量与节点数量、失败路径一致。

## 5. 防御性测试矩阵

| 类别 | 必测项 | 预期 |
| --- | --- | --- |
| 空输入 | 空 `ExecutionPlan` | 拒绝执行 |
| 拓扑错误 | `topological_order` 缺失或引用不存在 node | 拒绝执行 |
| 边错误 | edge 引用不存在 node/pin | 拒绝执行 |
| executor 缺失 | manifest_node_id 无 executor | 结构化诊断 |
| executor 异常 | executor 抛异常 | Failed 事件，依赖节点跳过 |
| cancellation | 执行中取消 | Cancelled 事件，剩余节点不执行 |
| round-trip | plan 序列化后再执行 | 语义不丢失 |
| 声纳主线 | M05 full sonar plan | Runtime 能按正式 plan 执行 |

## 6. 不做事项

本阶段不做：

- 真实 Bellhop/Kraken/RAM/PE 适配。
- Python Worker 远程执行。
- UI 可视化运行面板。
- 完整 Cache fingerprint 激活。
- 完整 RunSnapshot 持久化。
- 控制流/寻优循环状态机。

这些属于 M08/M09/M10/M11/M12 后续工作。M06 当前只负责让正式 ExecutionPlan 能被 Runtime 安全消费。

## 7. 完成标准

M06 本切片完成时，应满足：

1. `ExecutionPlan` 是 Runtime 的正式输入之一。
2. Runtime 不再只能依赖 `SimpleExecutionPlan` 做测试闭环。
3. M05 编译出的 passive sonar mock plan 可以执行。
4. 缺 executor、异常、取消、拓扑错误都有负向测试。
5. Runtime 事件链携带 node 级上下文。
6. 全量 CTest 通过。

## 8. 后续衔接

M06 对接完成后，建议顺序：

```text
M06 ExecutionPlan Runtime
  -> M10 Cache Fingerprint 接入 ExecutionPlan
  -> M11 RunSnapshot 记录 plan + events + provenance
  -> M12 Control Flow / Inversion Loop
  -> M07 Builtin Nodes / M13 Signal Synthesis
```

此顺序的理由是：先让执行闭环稳定，再接缓存和快照；否则 Cache/RunSnapshot 会继续围绕临时执行结构补丁式演化。

