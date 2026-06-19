# OpenOcean M10 缓存指纹第二切片开发日志

日期: 2026-06-19  
适用范围: M10 Cache Fingerprint 第二切片  
实现仓库: `E:\phD_sysu\Framework\OpenOcean-Framework`  
文档仓库: `E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 第一切片评估

M10 第一切片不是简陋实现，但只能标记为“基础可信”，不能标记为“完整生产收口”。

已经足够扎实的部分:

- `FingerprintBuilder` 已具备 checked API，能拒绝空 key、非法 schema version、NaN/Infinity。
- JSON canonicalization 已覆盖 object 字段顺序无关、array 顺序保留。
- `fingerprint_execution_plan(plan)` 已纳入 plan/node/pin/edge/topological_order、schema、type、adapter、mapping。
- `FileCacheStore` 已具备 magic/checksum 防腐，损坏缓存不会被 `exists()` 误判为命中。
- GCC Release、MSVC Debug 全量 CTest 已通过。

仍显得薄的部分:

- Runtime 尚未真正通过 `CacheStore + CacheKey` 判定节点 cache hit。
- Cache entry metadata 不完整，缺 producer、schema_version、created time 等可审计字段。
- `CachePolicy` 还没有实际约束 TTL、max_entries、max_bytes。
- 缺少并发 put/get/remove 回归测试。
- 本机缺 `lcov/genhtml`，无法生成行覆盖率 HTML，不能宣称 95% 行覆盖率。

## 2. 第二切片目标

本轮继续 M10，但仍不扩展到 M11 RunSnapshot、M08 Command Runtime 或 M09 Python Worker。

必须补齐:

- `RunContext` 支持为节点注入 `CacheKey`。
- `DAGExecutor` 在执行 `ExecutionPlan` 时通过 `ctx.cache_store()` 和节点 `CacheKey` 判定 cache hit。
- cache hit 不依赖 manifest id 私有特判，不读取 Blueprint Graph，不绕过 `ExecutionPlan`。
- `CacheEntry` 增加可审计 metadata，并随文件 round-trip。
- `CachePolicy` 至少让 TTL、max_entries、max_bytes 产生可测试行为。
- `FileCacheStore` 增加并发安全保护。
- 新增 happy-path、negative、round-trip、并发与损坏测试。

## 3. 第二切片功能覆盖矩阵

| 功能点 | 目标 |
| --- | --- |
| Runtime cache hit | 有 cache store + node cache key 时跳过 executor |
| Runtime cache miss | 未命中时仍要求 executor，不私有特判 |
| CacheEntry metadata | `content_type`、`producer`、`schema_version`、`created_unix_millis` round-trip |
| TTL policy | 过期 entry `exists()==false` 且 `get()` 不返回命中 |
| max_bytes policy | 超限 entry 拒绝写入 |
| max_entries policy | 达到条目上限后拒绝新增 key |
| 并发安全 | 多线程 put/get 同 key 不产生损坏缓存 |
| 防腐延续 | checksum/truncate/magic 错误仍返回 corrupt |
| 覆盖率约束 | 功能矩阵至少 95%，测试门禁 100% 通过 |

## 4. 非目标

- 不实现 RunSnapshot 持久化。
- 不实现 cache hit artifact 自动恢复到 downstream input。
- 不实现外部进程、Python Worker 或 UI cache 面板。
- 不把 cache 逻辑写成 Runtime 对某个 builtin/manifest 的特殊分支。

## 5. 验收命令

```powershell
cmake --build --preset gcc-release --target test_cache_store test_execution_plan_runtime
ctest --test-dir build/gcc-release -R "test_cache_store|test_execution_plan_runtime" --output-on-failure --timeout 120
cmake --build --preset msvc-debug --config Debug --target test_cache_store test_execution_plan_runtime
ctest --test-dir build/msvc-debug -C Debug -R "test_cache_store|test_execution_plan_runtime" --output-on-failure --timeout 120
ctest --test-dir build/gcc-release --output-on-failure --timeout 300
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 300
```

覆盖率报告仍按思想钢印约束执行: 没有实际 coverage artifact，不宣称行覆盖率数字。

## 6. 实际执行结果

实现日期: 2026-06-19

本轮已完成第二切片目标，不扩展到 M11 RunSnapshot、M08 Command Runtime、M09 Python Worker 或 UI cache 面板。

代码实现结果:

- `CacheEntry` 增加 `producer`、`schema_version`、`created_unix_millis` metadata，并在 `FileCacheStore` OOC2 文件格式中 round-trip。
- `FileCacheStore` 写入路径增加 schema/version 校验、created time 自动填充、TTL/max_entries/max_bytes 策略约束、metadata 长度防溢出校验、checksum 防腐和实例级互斥保护。
- `RunContext` 增加 node id 到 `CacheKey` 的注入、查询和清理接口。
- `DAGExecutor` 在执行 `compiler::ExecutionPlan` 时通过 `ctx.cache_store()` + node `CacheKey` 判定 cache hit，命中后跳过 executor，并发出 `kTaskSkippedByCache` 事件。
- Runtime cache hit 不依赖 manifest id 私有特判，不读取 Blueprint Graph，不绕过 `ExecutionPlan`。

新增/加厚测试:

- `FileCacheStore: metadata round-trips with payload`
- `FileCacheStore: put fills missing created time`
- `FileCacheStore: TTL policy hides expired entries`
- `FileCacheStore: max_bytes policy rejects oversized entries`
- `FileCacheStore: max_entries policy rejects new keys after limit`
- `FileCacheStore: concurrent put and get does not corrupt an entry`
- `DAGExecutor: skips node when injected CacheStore has its CacheKey`
- `DAGExecutor: cache miss still requires a runtime executor`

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

覆盖率结论:

- 本轮功能矩阵 9/9 完成，按功能覆盖可标记为第二切片 95%+。
- 声明测试门禁内测试 100% 通过: GCC Release 39/39、MSVC Debug 39/39、coverage 插桩相关测试 4/4。
- 不能声明数值化行覆盖率。原因是本机 `gcc-coverage` 配置阶段提示 `lcov/genhtml 未安装`，且 `coverage` build target 不存在。

## 7. 剩余边界

- 尚未实现 cache artifact 自动恢复到 downstream input。
- 尚未实现 RunSnapshot 持久化和 cache provenance 汇总。
- 尚未实现跨进程 cache 文件锁；当前为单进程 `FileCacheStore` 实例级互斥。
- 尚未实现 LRU/eviction，只实现 max_entries 写入拒绝和 TTL 命中隐藏。
