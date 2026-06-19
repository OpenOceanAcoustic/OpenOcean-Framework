# OpenOcean M06 Runtime 对接执行计划

日期：2026-06-19
适用范围：M05 Graph Compiler 完成后，M06 DAG Runtime 对接正式 `ExecutionPlan v0`
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 当前判断

M05 已经把 M03 Blueprint Graph 与 M04 PinType 内核接通，并能输出 `ExecutionPlan v0`。当前主线已经形成：

```text
Canonical Data Contract
  -> Blueprint Graph
  -> PinType / Capability / DomainRole 校验
  -> GraphCompiler
  -> ExecutionPlan v0
```

因此 M06 的第一优先级不是接入真实 Bellhop、PE 或 AI provider，而是让 Runtime 正式消费 M05 的 `ExecutionPlan v0`，并把现有 `SimpleExecutionPlan` 降级为测试/兼容辅助。

## 2. 合并的设计审计结论

本计划吸收 `评审/2026-06-19_M06_Runtime设计审计/README.md` 的结论：

- M06 是可信运行层，不是算法层。
- Runtime 只执行 `ExecutionPlan`，不能反读 Blueprint Graph。
- Runtime 事件必须延续 M05 的 node/schema/type/adapter/mapping 上下文。
- M06 必须给 M10 Cache 与 M11 RunSnapshot 留稳定 hook。
- `ParameterSet`、metadata、任意 JSON 仍只能作为扩展袋，不能成为主运行数据通道。

正确方向：

```text
M05 ExecutionPlan v0
  -> M06 Runtime Adapter / Task Plan
  -> Scheduler + ThreadPool
  -> RunContext canonical data store
  -> ExecutionEvent provenance context
  -> Cache decision hook
  -> RunSnapshot hook
```

## 3. 本轮实现目标

本轮严格实现 M06 的第一个可验收切片：

1. `DAGExecutor` 新增正式入口：

```cpp
ExecutionResult execute(const compiler::ExecutionPlan& plan, RunContext& ctx);
```

2. 新增 `NodeExecutorRegistry`：

```text
manifest_node_id -> NodeExecutor
```

3. `RunContext` 新增最小 canonical 数据通道：

```text
node_id + pin_id + schema_id + type_id -> payload
```

4. `ExecutionEvent` 扩展 provenance 字段：

```text
run_id, graph_id, plan_id, node_id, manifest_node_id,
plugin_id, schema_id, type_id, adapter_id, dataset_mapping_id
```

5. Runtime 支持 fake cache decision：

```text
mark_cached_node(node_id) -> SkippedByCache event/result
```

## 4. 实施切片

### S1：ExecutionPlan 结构门禁

必须拒绝：

- 空 plan。
- 缺失 `topological_order`。
- `topological_order` 引用不存在 node。
- `topological_order` 未覆盖全部 node。
- edge 引用不存在 node。
- edge 引用不存在 pin。
- 重复 node id。

### S2：NodeExecutorRegistry

必须覆盖：

- 注册 executor 成功。
- 空 manifest id 拒绝。
- 空 executor 拒绝。
- 重复注册拒绝。
- clear 后无法再查到 executor。
- 缺 executor 时 Runtime 产生结构化诊断。

### S3：ExecutionPlan Runtime

必须覆盖：

- M05 风格 plan 能按拓扑顺序执行。
- executor 能通过 `RunContext` 写入和读取 canonical payload。
- 失败 executor 产生 Failed 事件和诊断。
- 下游依赖节点被取消。
- 执行前取消时 executor 不运行，全部任务进入 cancelled。
- cached node 可跳过且无需 executor。

### S4：事件和诊断上下文

事件必须至少能验证：

- `run_id`
- `graph_id`
- `plan_id`
- `node_id`
- `manifest_node_id`
- `adapter_id`
- `dataset_mapping_id`

诊断必须能验证：

- 缺 executor 定位到 `node_id`。
- 坏 pin 定位到 `node_id` + `pin_id`。
- executor 异常定位到 `node_id`。

## 5. 测试与覆盖率门禁

用户要求：

- 核心覆盖率目标：95%。
- M06 新增单元测试行为覆盖：100%。

本轮按以下方式执行：

| 项 | 门禁 |
| --- | --- |
| 新增 Runtime 公共接口 | 必须有单元测试 |
| 新增失败路径 | 必须有负向测试 |
| 新增事件字段 | 必须有断言 |
| 新增数据通道 | 必须有隔离测试 |
| 全量测试 | GCC Release 与 MSVC Debug CTest 必须通过 |
| 覆盖率报告 | 优先使用 `gcc-coverage` preset；如果本机缺少 lcov/genhtml，必须记录不可生成原因 |

## 6. 不做事项

本切片不做：

- 真实 Bellhop/Kraken/RAM/PE 适配。
- Python Worker 远程执行。
- UI 可视化运行面板。
- 完整 Cache fingerprint。
- 完整 RunSnapshot 持久化。
- 控制流、寻优循环、反演状态机。

## 7. 完成标准

M06 本切片完成时应满足：

1. Runtime 正式入口消费 M05 `ExecutionPlan v0`。
2. `SimpleExecutionPlan` 仍可用，但不再是唯一 Runtime 闭环。
3. M05 风格 passive sonar mock plan 可执行。
4. 缺 executor、异常、取消、拓扑错误、坏 pin、缓存跳过均有测试。
5. Runtime 事件链携带 node/schema/type/adapter/mapping 上下文。
6. 全量 CTest 通过。
7. 覆盖率命令已执行或明确说明本机工具缺失。

## 8. 后续衔接

本切片完成后，建议顺序：

```text
M06 ExecutionPlan Runtime
  -> M10 Cache Fingerprint 接入 ExecutionPlan
  -> M11 RunSnapshot 记录 plan + events + provenance
  -> M12 Control Flow / Inversion Loop
  -> M07 Builtin Nodes / M13 Signal Synthesis
```

## 9. 2026-06-19 收尾修复链接

本计划的第一切片实现后，新增一轮完成度审计。审计结论：M06 Runtime 第一切片已通过基础执行测试，但仍需先修复 P1 风险，才能进入端到端集成门禁。

收尾修复方案见：

`执行计划/2026-06-19_M06_Runtime收尾修复执行方案/README.md`

本轮已执行：

- 拒绝重复 `topological_order` 节点。
- 拒绝数据边 source 出现在 target 之后的非法拓扑。
- 增加调度器无 ready/no running 的保护诊断。
- 串行化 Runtime `EventSink` 回调，保护 UI/CLI/provenance 订阅。
- 补齐 `GraphCompiler -> ExecutionPlan v0 -> DAGExecutor` 端到端门禁：M05 passive sonar fixture 编译为 9 节点、8 边计划，并由 mock `NodeExecutorRegistry` 完成 Runtime 执行和 provenance 断言。

这轮修复服务于新增思想钢印：OpenOcean 的长期使用体验应接近 UE5 Blueprint 式低代码图系统；ComfyUI 式数据流体验可以作为早期子集参考，但可执行语义必须保持 `Blueprint Graph -> GraphCompiler -> ExecutionPlan -> DAG Runtime` 的强契约链路。

当前状态：M06 可标记为 Runtime 第一切片完成候选；完整 CacheStore/fingerprint、RunSnapshot、真实内置节点、Command/Python 节点和 UE5 Blueprint-like 控制流/调试能力仍分别由后续 M10、M11、M07、M08/M09、M12/M17 承接。
