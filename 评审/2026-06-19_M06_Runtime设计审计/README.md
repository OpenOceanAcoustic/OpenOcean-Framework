# OpenOcean M06 Runtime 设计审计报告

日期：2026-06-19  
时区：Asia/Shanghai  
审计视角：资深架构师 + 被动声纳方程主线守门  
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`  
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 审计结论

当前里程碑已经从 M01-M05 的“契约骨架”推进到可以进入 M06 的候选状态，但 M06 不应直接扩展为真实声学算法运行，也不应把现有 `SimpleExecutionPlan` 继续当成正式执行入口。

M06 的正确定位是：

```text
M05 ExecutionPlan v0
  -> M06 Runtime Adapter / Task Plan
  -> Scheduler + ThreadPool
  -> RunContext
  -> ExecutionEvent
  -> Cache decision hook
  -> RunSnapshot / provenance hook
```

也就是说，M06 是“可信运行层”，不是“算法层”。它的第一目标不是跑 Bellhop、PE、AI provider，而是证明一个由 M05 编译出的被动声纳工作流可以被确定性调度、可取消、可诊断、可记录、可缓存判定，并且所有运行事件仍能追溯到 `graph_id`、`node_id`、`pin_id`、`schema_id`、`type_id`、`adapter_id` 和 `dataset_mapping_id`。

总体判断：

| 项 | 判断 |
| --- | --- |
| 是否可以进入 M06 | 可以，但必须先补 ExecutionPlan 到 Runtime 的适配门禁 |
| M06 当前最大风险 | Runtime 仍消费 `SimpleExecutionPlan`，尚未消费 M05 正式 `ExecutionPlan` |
| 是否存在主线偏移 | 有轻微风险：如果继续沿 SimplePlan 开发，会绕开 M03-M05 契约脊柱 |
| 当前最小可行目标 | 用 M05 `ExecutionPlan v0` 执行 mock DAG，并产出结构化事件 |
| 不应做的事 | 不接真实 Bellhop/PE/AI provider，不让 Runtime 反读 Blueprint Graph，不用任意 JSON 代替 canonical contract |

## 2. 审计依据

本报告综合以下当前事实源：

- `当前/智能体工作包/C++模块/M06_cpp_dag_runtime.md`
- `当前/智能体工作包/C++模块/M05_cpp_graph_compiler.md`
- `执行计划/2026-06-19_M05偏移修复与契约收口计划/README.md`
- `执行计划/2026-06-18_固定数据契约与SDK_UI转译方案/README.md`
- `评审/2026-06-15_产品架构评审/05_milestone_roadmap_review.md`
- `代码评审/2026-06-18/M05_graph_compiler_开发报告.md`
- 实现仓库当前代码：
  - `cpp/include/openocean/compiler/execution_plan.hpp`
  - `cpp/include/openocean/runtime/dag_executor.hpp`
  - `cpp/src/runtime/dag_executor.cpp`
  - `cpp/include/openocean/runtime/run_context.hpp`
  - `cpp/include/openocean/runtime/execution_event.hpp`

## 3. 当前状态判断

### 3.1 M05 已提供可承接的正式输入

M05 当前已经完成以下关键收口：

- `ExecutionPlan v0` 不引用开发者 C++ 类型或 Python 类型。
- `PlanNode` 保留 `plugin_id`、`manifest_node_id`、`contract_version`、`adapter_id`、`dataset_mapping_id`、`input_mode`、`streaming_mode`。
- `PlanPinContract` 保留 `schema_id`、`contract_version`、`type_id`、`adapter_id`、`dataset_mapping_id`。
- 示例 `examples/workflows/sonar_mock_workflow.json` 已覆盖完整被动声纳主链路。
- 已有从示例 JSON 进入 GraphCompiler 的 compile-only 集成测试。

这意味着 M06 不再缺“上游契约输入”。M06 的工作应从接收 `compiler::ExecutionPlan` 开始，而不是继续以自造的 `SimpleExecutionPlan` 为主线。

### 3.2 M06 已有基础设施原型，但边界仍偏基础设施层

当前 `DAGExecutor` 已经具备可复用基础能力：

- 依赖计数调度。
- ThreadPool 并行执行。
- `RunContext` 聚合线程池、缓存、诊断、日志、取消令牌和事件回调。
- 任务生命周期事件。
- 上游失败后的下游取消。
- 缓存 hook 位置已预留。

但它当前的正式入口仍是：

```cpp
ExecutionResult execute(const SimpleExecutionPlan& plan, RunContext& ctx);
```

这在 M00 基础设施阶段是合理的，在 M06 正式阶段则必须收口。否则 Runtime 会绕过 M03-M05 的 Schema、PinType、Compiler 和 ExecutionPlan，形成第二套事实源。

## 4. 与思想钢印的符合性审计

### 4.1 符合项

M06 当前设计中符合思想钢印的部分：

- Runtime 不直接执行 Blueprint Graph，方向正确。
- `RunContext` 已经承担运行期上下文，而不是让任务函数散落访问全局对象。
- `ExecutionEvent` 已预留 provenance 事件通道。
- 缓存检查已经作为运行期决策点预留，而不是在编译器里执行。
- 取消、失败传播、任务状态是 Runtime 职责，符合 M06 边界。

### 4.2 偏移风险

当前主要偏移风险有四个：

| 风险 | 严重度 | 说明 |
| --- | --- | --- |
| `SimpleExecutionPlan` 继续成为主入口 | P0 | 会绕开 M05 `ExecutionPlan v0`，导致契约脊柱断裂 |
| Runtime 任务缺少 canonical contract 引用 | P1 | 事件、诊断、缓存无法稳定回溯到 schema/type/adapter/mapping |
| cache hook 没有 fingerprint 输入 | P1 | 当前缓存计数永远为零，M10 难以接入真实缓存命中 |
| RunSnapshot/provenance 字段未定义映射 | P1 | 事件流有了，但还没有完整快照语义 |

## 5. M06 必须守住的设计边界

### 5.1 Runtime 只执行 ExecutionPlan

M06 不应接收 Blueprint Graph、UI metadata、任意 JSON 或 SDK 私有对象。合法输入应是 M05 产物：

```text
compiler::ExecutionPlan
  nodes[]
    node_id
    manifest_node_id
    plugin_id
    contract_version
    adapter_id
    dataset_mapping_id
    input_mode
    streaming_mode
    inputs/outputs schema_id + type_id
  edges[]
    from_node_id/from_pin_id
    to_node_id/to_pin_id
    schema_id
    from_type_id/to_type_id
```

Runtime 可以把它转换为内部 `TaskPlan`，但不能丢失上述字段。

### 5.2 Task 不等于 Node，Task 必须保留溯源

M06 可以把一个 PlanNode 展开为一个或多个 Task。比如真实声场模型可能拆成准备输入、启动进程、读取输出、转换 contract 四步。但每个 Task 必须保留：

- `run_id`
- `graph_id`
- `plan_id`
- `node_id`
- `manifest_node_id`
- `plugin_id`
- `schema_id` 或涉及的 pin contract
- `task_id`
- `attempt`
- `cache_key` 或 cache decision input

否则 M11 RunSnapshot 只能记录“任务 3 失败”，不能回答“哪一个声纳方程角色、哪条边、哪个输入契约失败”。

### 5.3 Runtime 不做类型校验，但必须信任并携带校验结果

M04/M05 已经负责类型、单位、坐标、采样、能力和角色顺序校验。M06 不应重复实现 `TypeRegistry::check_connection()`。

M06 要做的是：

- 拒绝明显无效的 ExecutionPlan 结构，例如空 node id、边引用不存在、拓扑顺序缺失。
- 执行前生成可运行 Task DAG。
- 将 M05 已确认的 contract 字段带入事件、缓存和快照。
- 对运行期缺输入、adapter 失败、节点异常、取消、超时做诊断。

### 5.4 `ParameterSet` 仍只能是扩展袋

Runtime 不能把节点输入统一退化为一个大 `ParameterSet` 或任意 JSON。M06 可接受 mock callable，但正式设计必须表达：

```text
RunContext data store
  contract key: node_id + pin_id + schema_id + type_id
  value: canonical contract object or serialized canonical payload
```

SDK/Python/EXE 节点可以有自己的本地类型，但进入 Runtime 数据通道前必须经 adapter 转成 canonical contract。

## 6. M06 与被动声纳方程角色的关系

M06 不改变声纳方程语义，但它决定这些语义能否在运行期保持可审计。

| 声纳角色 | M06 运行期要求 |
| --- | --- |
| Source / SL | 外部文件、replay、live stream 必须通过 `input_mode`、`adapter_id`、`dataset_mapping_id` 进入事件和输入加载阶段 |
| Environment | 环境状态可能大、动态、时变；Runtime 需要支持复用、缓存判定和 provenance |
| Propagation / TL | 长任务、外部模型、AI provider 都必须支持取消、超时、失败诊断和 cache key |
| Noise / Reverberation | 作为一等节点运行，不能被 Runtime 合并成传播模型内部字段 |
| Receiver / Array / DI | 接收机是物理平台与阵列状态；不能在 Runtime 里与 Detection/DT 混名 |
| Synthesis | 必须消费 capability 已校验的传播、噪声、混响、接收机输入 |
| Processing / Detection | 后续可引入 DT、分类、反演，但 M06 只负责任务调度和事件 |
| Result Sink | 结果产物、报告、可视化引用必须进入 provenance，而不是只写临时文件 |

## 7. 建议的 M06 最小实现切片

### Slice 1：ExecutionPlan 适配层

新增一个显式适配入口：

```cpp
ExecutionResult execute(const compiler::ExecutionPlan& plan, RunContext& ctx);
```

内部可以先转换为兼容的 `TaskPlan`，但 `SimpleExecutionPlan` 应降级为测试辅助或兼容层。

验收：

- 可执行 M05 示例 workflow 编译出的 `ExecutionPlan`。
- 每个 PlanNode 至少生成一个 Task。
- Task 依赖来自 PlanEdge 和 topological order。
- 空 plan、断边、重复 node id、缺拓扑顺序均有负向测试。

### Slice 2：ExecutionEvent 扩展

当前事件只有 task id、node name、message 等基础字段。M06 应扩展或包裹事件上下文：

- `run_id`
- `graph_id`
- `plan_id`
- `node_id`
- `pin_id`
- `plugin_id`
- `schema_id`
- `type_id`
- `adapter_id`
- `dataset_mapping_id`
- `state`
- `timestamp`
- `duration_ms`

验收：

- `RunStarted`、`TaskStarted`、`TaskCompleted`、`TaskFailed`、`TaskCancelled`、`RunCompleted` 顺序稳定。
- 失败事件能定位到 `node_id`。
- 外部输入节点事件能携带 `adapter_id` 和 `dataset_mapping_id`。

### Slice 3：RunContext 数据通道

M06 需要在 `RunContext` 中定义最小数据交换模型。第一版可以是轻量接口，不必实现复杂对象存储：

```text
put(node_id, pin_id, schema_id, type_id, payload)
get(node_id, pin_id, schema_id, type_id)
```

验收：

- 下游任务只能读取已完成上游输出。
- 缺输入返回结构化诊断。
- 数据键包含 schema/type，不只包含 pin name。

### Slice 4：缓存判定 hook

当前 `DAGExecutor` 有 cache hook，但没有 fingerprint 输入。M06 不需要完成 M10，但要给 M10 留稳定入口：

```text
CacheDecisionInput
  graph_id
  node_id
  manifest_node_id
  plugin_id
  contract_version
  input schema/type ids
  adapter_id
  dataset_mapping_id
  physical_assumption hash placeholder
```

验收：

- 未配置 cache 时正常执行。
- 配置 fake cache 时可产生 `SkippedByCache`。
- cache skip 仍发事件并进入结果统计。

### Slice 5：取消、失败传播、确定性测试

并发 bug 是 M06 最大工程风险。M06 必须保留确定性测试模式：

- 单线程 ThreadPool 模式。
- 可控 fake task。
- 手动阻塞点。
- 事件序列断言。
- 超时测试必须短而稳定。

验收：

- 上游失败后下游取消。
- 用户取消后未启动任务进入 cancelled。
- 正在运行任务收到取消令牌后可协作退出。
- 重复运行不会共享残留状态。

## 8. 不建议现在做的内容

以下内容应明确延后，避免 M06 膨胀：

- 接真实 Bellhop、Kraken、RAM、PE 或 AI provider。
- 做完整控制流、循环、寻优节点；这些属于 M12 及之后。
- 做完整 cache fingerprint；M06 只保留 hook 和字段映射。
- 做完整 RunSnapshot 存储格式；M06 先保证事件语义完整。
- 让 Runtime 重新校验 PinType、单位、能力；这属于 M04/M05。
- 让 UI 或 SDK 直接喂任意 JSON 给 Runtime。

## 9. M06 进入门禁

进入 M06 实现前，应先完成以下门禁：

1. 明确 `ExecutionPlan -> TaskPlan` 字段映射表。
2. 明确 `ExecutionEvent` 需要携带的最小 provenance 字段。
3. 明确 Runtime 数据通道的 key 结构，至少包含 node/pin/schema/type。
4. 明确 cache decision input 的预留字段。
5. 明确 `SimpleExecutionPlan` 的定位：测试辅助，不再是正式主线。

建议把这些门禁作为 M06 的第一批提交，而不是等 Runtime 写完后补文档。

## 10. 验收矩阵

| 场景 | 预期 |
| --- | --- |
| M05 示例 workflow 编译后进入 Runtime | 生成 Task DAG 并完成 mock 执行 |
| 三节点线性 DAG | 事件顺序稳定，全部成功 |
| 并行分支 | 无依赖节点可并行，结果计数正确 |
| 上游失败 | 下游取消，诊断包含 node_id |
| 用户取消 | 未启动任务取消，运行中任务协作退出 |
| 缓存命中 | 任务跳过但事件和 provenance 仍记录 |
| 外部输入节点 | 事件携带 adapter/mapping/input_mode |
| 缺输入 payload | Runtime 拒绝并诊断到 node/pin/schema |
| 重复运行 | run_id 隔离，事件和数据不串扰 |

## 11. 退出标准

M06 完成候选必须满足：

- Runtime 正式入口消费 M05 `ExecutionPlan v0`。
- `SimpleExecutionPlan` 仅保留为测试/兼容辅助。
- RunContext 有最小 canonical data store 或等价接口。
- ExecutionEvent 能支撑 M11 RunSnapshot。
- Cache hook 能支撑 M10 接入，至少 fake cache 可测。
- 全量 CTest 通过，且包含失败、取消、缓存、事件顺序、重复运行隔离的负向测试。

## 12. 最终建议

当前最优下一步不是继续修 M05，也不是直接开发真实声学节点，而是启动一个很窄的 M06 接口对齐切片：

```text
compiler::ExecutionPlan
  -> runtime::TaskPlan adapter
  -> DAGExecutor execution
  -> ExecutionEvent provenance
  -> fake CacheDecision
  -> mock RunContext data flow
```

这个切片完成后，OpenOcean 才真正从“可编译工作流”进入“可信运行工作流”。随后 M10 Cache、M11 RunSnapshot、M07 Builtin Nodes、M08 Command Runtime 才有稳定落点。
