# OpenOcean M10 缓存指纹收口执行方案

日期: 2026-06-19  
适用范围: M10 Cache Fingerprint 收口切片  
实现仓库: `E:\phD_sysu\Framework\OpenOcean-Framework`  
文档仓库: `E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景判断

M10 第一、第二切片已经完成稳定指纹、ExecutionPlan 指纹、FileCacheStore 防腐、metadata/policy round-trip，以及 Runtime 通过 `CacheStore + CacheKey` 跳过 executor 的基础路径。

但这还不是完整 M10。严格 Cache 基础设施必须证明:

```text
第一次运行 executor
  -> 自动生成节点 CacheKey
  -> 写入节点输出 artifact
第二次运行同一 ExecutionPlan
  -> 自动命中 cache
  -> 恢复节点输出 payload
  -> 下游节点继续执行
  -> 事件和诊断可审计
```

## 2. 本轮必须完成

- Runtime 自动为 `ExecutionPlan` 节点生成可解释 `CacheKey`。
- Cache key 必须纳入节点契约、输入契约、输出契约、adapter/mapping/input mode/streaming mode，以及上游 canonical payload 摘要。
- 节点 executor 成功后，Runtime 将该节点声明的输出 payload 打包成 cache artifact。
- cache hit 时，Runtime 必须校验 artifact content type、schema version 和输出 pin 契约，再恢复到 `RunContext` canonical data store。
- cache hit 不允许只跳过 executor 而不恢复输出。
- cache miss 或 cache artifact 损坏时，Runtime 必须诊断并回退执行 executor，不得误命中。
- `FileCacheStore` 的 `max_entries` 和 `max_bytes` 必须按总量策略约束，不能只检查单条 entry。
- `refresh_on_hit` 必须影响后续驱逐顺序。

## 3. 当前不作为 M10 阻塞项

- RunSnapshot 持久化和 cache provenance 汇总归 M11。
- 子工作流/控制流 cache 需要 M12 的子图和控制节点语义，当前只能保证普通 `ExecutionPlan` 节点级 cache 闭环。
- UI cache 面板、CLI cache 管理命令、远程对象存储不进入本轮。

## 4. 功能覆盖矩阵

| 功能点 | 验收 |
| --- | --- |
| 自动 node CacheKey | 不手动 `ctx.set_cache_key` 也能第二次命中 |
| 输出 artifact 写入 | 第一次运行后 cache store 存在节点输出 |
| 输出 artifact 恢复 | 第二次运行跳过上游 executor，下游仍读到 payload |
| cache miss 回退 | 未命中时仍执行 executor |
| cache corrupt 回退 | 损坏/契约不匹配时不误命中，发出 warning 诊断 |
| key 语义变化 | 上游 payload、node contract、adapter/mapping/schema/type 变化会改变 key |
| max_entries 总量 | 达到上限时驱逐最旧 entry，不无限增长 |
| max_bytes 总量 | 总字节数受限；单条超限拒绝 |
| refresh_on_hit | 命中刷新最近使用时间，降低被驱逐概率 |

## 5. 验收命令

```powershell
cmake --build --preset gcc-release --target test_cache_store test_fingerprint test_execution_plan_runtime
ctest --test-dir build/gcc-release -R "test_cache_store|test_fingerprint|test_execution_plan_runtime" --output-on-failure --timeout 180
cmake --build --preset gcc-release
ctest --test-dir build/gcc-release --output-on-failure --timeout 180
cmake --build --preset msvc-debug
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 180
cmake --preset gcc-coverage
cmake --build --preset gcc-coverage --target test_cache_store test_fingerprint test_execution_plan_runtime test_result
ctest --test-dir build/gcc-coverage -R "test_cache_store|test_fingerprint|test_execution_plan_runtime|test_result" --output-on-failure --timeout 180
```

覆盖率仍按思想钢印: 没有真实 coverage artifact，不声明数值化行覆盖率。

## 6. 实际执行结果

执行日期: 2026-06-19

已完成:

- `DAGExecutor::execute(const ExecutionPlan&, RunContext&)` 现在会在节点就绪时自动生成 node-level `CacheKey`。
- 自动 `CacheKey` 纳入:
  - `graph_id`、`plan.version`
  - `node_id`、`manifest_node_id`、`plugin_id`、`contract_version`
  - `adapter_id`、`dataset_mapping_id`、`input_mode`、`streaming_mode`
  - input/output pin 的 `pin_id`、`schema_id`、`contract_version`、`type_id`、adapter/mapping
  - 上游 canonical payload 的 size 与二进制摘要
- 节点 executor 成功后，Runtime 会把该节点声明的 outputs 打包成 `application/vnd.openocean.runtime-node-cache.v1` artifact 写入 `CacheStore`。
- cache hit 时，Runtime 会先校验 content type、schema version、payload magic、output 数量和 pin/schema/type/contract 是否匹配；校验通过后恢复输出 payload 到 `RunContext`。
- cache hit 不再只是跳过 executor；如果不能恢复输出，则不允许误命中。
- cache 读取损坏、artifact 契约不匹配或打包失败时，Runtime 发出 warning 诊断并回退执行 executor。
- `FileCacheStore` 的 `max_entries` 改为驱逐最旧 entry，而不是直接拒绝新增。
- `FileCacheStore` 的 `max_bytes` 改为按真实缓存文件总字节数约束；单条超过限制仍拒绝。
- `refresh_on_hit` 会刷新文件最近使用时间，影响后续驱逐顺序。

新增/修改测试:

- `DAGExecutor: second run restores cached node output for downstream nodes`
- `DAGExecutor: upstream payload changes invalidate downstream node cache`
- `DAGExecutor: corrupt runtime cache falls back to executor with diagnostic`
- `DAGExecutor: injected CacheKey does not skip without restorable runtime artifact`
- `FileCacheStore: max_entries policy evicts oldest entry after limit`
- `FileCacheStore: max_bytes policy evicts oldest entries by total size`
- `FileCacheStore: refresh_on_hit protects recently used entry from eviction`

验证结果:

```powershell
cmake --build --preset gcc-release
ctest --test-dir build/gcc-release --output-on-failure --timeout 180
# 39/39 passed

cmake --build --preset msvc-debug
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 180
# 39/39 passed

cmake --preset gcc-coverage
cmake --build --preset gcc-coverage --target test_cache_store test_fingerprint test_execution_plan_runtime test_result
ctest --test-dir build/gcc-coverage -R "test_cache_store|test_fingerprint|test_execution_plan_runtime|test_result" --output-on-failure --timeout 180
# 4/4 passed

cmake --build --preset gcc-coverage --target coverage
# failed: No rule to make target 'coverage'
```

## 7. 收口状态

当前可标记:

```text
M10 node-level Cache Fingerprint / CacheStore / Runtime cache loop: 完成候选
```

仍不标记为已经完成的相邻能力:

- M11 RunSnapshot 持久化与 cache provenance 汇总。
- M12 子工作流/控制流 cache。
- UI cache 面板、CLI cache 管理命令、远程对象存储。
- 数值化行覆盖率报告；本机仍缺 `lcov/genhtml`，且没有 `coverage` target。
