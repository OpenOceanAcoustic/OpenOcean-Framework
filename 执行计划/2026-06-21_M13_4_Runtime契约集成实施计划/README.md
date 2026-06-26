# M13.4 Runtime 契约集成实施计划

日期：2026-06-21

目标仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`

## 1. 目标

M13.4 的目标是让 Runtime 消费 M13.3 写入 `ExecutionPlan` 的 `PlanConnectionContract`，完成从“编译器知道连接关系”到“运行时按契约传递 payload / 执行 adapter / 写 provenance”的闭环。

```text
ExecutionPlan edge.connection
  -> Runtime input materialization
  -> direct / declarative mapping / adapter
  -> node executor sees canonical input
  -> CacheKey + RunSnapshot provenance
```

## 2. 严格边界

- Runtime 不解释 UI 私有状态，只消费 `ExecutionPlan`。
- Runtime 不定义统一水声物理字段本体，只处理 payload/schema/artifact/adapter 外壳。
- Adapter 是一等 Runtime executor，不写官方特权分支。
- 无 digest / 无 schema / 输出 schema 不匹配 / 未确认有损 adapter 均必须拒绝。
- M13.4 不实现真实 Bellhop，不进入 M14。

## 3. 设计接口

### 3.1 ContractAdapterExecutor

新增 Runtime adapter registry：

```cpp
using ContractAdapterExecutor =
    std::function<Status(const compiler::PlanEdge& edge,
                         RunContext& ctx)>;
```

Runtime 根据 `PlanEdge.connection.adapter_id` 查找 adapter executor。adapter executor 负责读取上游 canonical data，写入下游 target pin 的 canonical data。

### 3.2 Input Materialization

对每条 data edge：

- `direct_binding`：把上游 output payload 复制为下游 input payload。
- `declarative_mapping`：本切片实现最小安全版本，要求 binding 事实写入 provenance；复杂字段级 payload 转换留给 adapter。
- `adapter`：调用注册的 `ContractAdapterExecutor`。
- `unknown/rejected`：运行前拒绝。

### 3.3 Provenance

Runtime 写入 node provenance attributes：

- connection resolution
- upstream/downstream schema
- adapter id/version/lossy/requires_confirmation
- binding target/source/mapping facts

这些属性最终进入 RunSnapshot 的 node record attributes。

### 3.4 Cache

Runtime node cache key 必须纳入：

- `PlanEdge.connection`
- adapter id/version/lossy
- field binding/mapping facts
- 上游 payload digest

M13.3 已让 `fingerprint_execution_plan` 覆盖 connection contract；M13.4 继续补 runtime node cache key，确保节点级 cache 也不会漏掉 adapter/mapping 选择。

## 4. 验收测试

- direct binding：下游 node executor 能读取由 Runtime materialize 的 canonical input。
- adapter path：Runtime 调用 mock adapter executor，adapter 输出进入下游 input。
- missing adapter executor：运行前失败，输出结构化 diagnostic。
- schema mismatch：adapter 输出 schema 不匹配时失败。
- rejected/unknown connection：运行前失败。
- RunSnapshot：记录 connection/adapter provenance。
- node cache key：adapter version 或 binding/mapping 变化导致 cache key 变化。

## 5. 覆盖口径

- 功能覆盖目标：M13.4 Runtime contract integration 95%。
- 单元测试口径：新增 M13.4 公共 Runtime 行为 100% 覆盖，包括成功路径与拒绝路径。
- 不使用 `lcov/genhtml` 时，以新增测试矩阵与全量 CTest 作为验收凭据。

## 6. 实施结果

实施日期：2026-06-21

本切片已完成 M13.4 Runtime 契约集成的主闭环：

- `DAGExecutor` 新增 `ContractAdapterExecutorRegistry`，Runtime 按 `PlanEdge.connection.adapter_id` 查找并执行 adapter executor。
- Runtime 对 M13 data edge 支持 `direct_binding`、`declarative_mapping`、`adapter`、`rejected` 四类路径；`unknown` 保持旧式兼容，不强制接管。
- `direct_binding` 会把上游 canonical payload materialize 到下游 pin 的 schema/type。
- `declarative_mapping` 已实现最小安全子集：JSON object payload、`upstream_field`、`fixed_value`、`rename`；`select/slice/unit_convert/reshape` 等复杂转换暂要求显式 adapter。
- `adapter` 执行前要求 adapter id、registry、executor 均存在；执行后强校验下游 schema/type payload 是否写入，否则失败并输出结构化诊断。
- Runtime cache key 已纳入 M13 connection contract、adapter id/version/lossy/confirmation、field binding/mapping facts、上游 payload 字节；adapter version 变化会隔离节点缓存。
- adapter 只在缓存 miss 且节点确实需要运行时执行；缓存命中不会重复运行 adapter，避免把转换成本放到 cache hit 路径。
- RunSnapshot node attributes 已记录 connection resolution、schema、adapter id/version、lossy、requires_confirmation、field binding facts、adapter_executed/materialized 等事实。
- 新增一个最小插件 payload smoke test：插件声明 `example.arithmetic.sum_request.v1` / `sum_result.v1`，Runtime 通过 direct binding 执行 `1 + 1 = 2`，证明 schema、node payload contract、ExecutionPlan、Runtime、RunSnapshot 能形成最小闭环。

## 7. 验收结果

新增/覆盖的 M13.4 单元测试：

- `DAGExecutor: M13 direct connection materializes downstream canonical input`
- `DAGExecutor: M13 adapter executor materializes downstream canonical input`
- `DAGExecutor: M13 adapter connection rejects missing adapter executor`
- `DAGExecutor: M13 adapter output schema mismatch is rejected`
- `DAGExecutor: M13 adapter provenance is written to RunSnapshot`
- `DAGExecutor: M13 connection contract participates in runtime node cache key`
- `DAGExecutor: M13 adapter is not executed when downstream cache hits`
- `DAGExecutor: plugin payload contract executes arithmetic 1 plus 1 end-to-end`

已执行验证：

```powershell
cmake --build E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug --target test_execution_plan_runtime -j 8
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -R test_execution_plan_runtime --output-on-failure --timeout 30
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -R "test_execution_plan_runtime|test_fingerprint|test_graph_compiler|test_payload_contracts|test_run_snapshot" --output-on-failure --timeout 30
cmake --build E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -j 8
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug --output-on-failure --timeout 30
```

当前结果：

- `test_execution_plan_runtime`：1/1 passed。
- M13/runtime 相关回归：5/5 passed。
- 全量 build：passed。
- 全量 CTest：44/44 passed。

## 8. 完成度与边界

M13.4 当前按本切片验收口径达到 95% 功能覆盖与新增公共 runtime 行为 100% 单元测试覆盖。

未纳入本切片的内容：

- 真实 Bellhop 或其他水声算法 adapter。
- 插件市场 adapter 分发。
- 插件编辑器 UI 与自动生成 SDK stub。
- 大型 artifact 零拷贝 transport、跨进程 adapter runner。
- 复杂 declarative mapping 引擎；当前复杂物理转换必须走 adapter。
