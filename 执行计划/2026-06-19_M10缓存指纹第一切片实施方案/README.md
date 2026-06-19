# OpenOcean M10 缓存指纹第一切片实施方案

日期: 2026-06-19  
适用范围: M10 C++ Cache Fingerprint 第一切片  
实现仓库: `E:\phD_sysu\Framework\OpenOcean-Framework`  
文档仓库: `E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 文档事实

根据 `当前/智能体工作包/C++模块/README.md`，M07 之后推荐顺序为:

```text
M07 -> M10 -> M11 -> M08 -> M09
```

根据 `执行计划/2026-06-19_里程碑提交完成与未完成标记/README.md`，M10 Cache Fingerprint 仍标记为未完成。M06/M07 已经提供 `ExecutionPlan`、`ExecutionEvent`、canonical node/pin/schema/type payload 通道和 builtin 最小联通链路，因此 M10 的下一步是把缓存指纹做成可审计、可防腐、可回归的基础层。

## 2. 本轮目标

本轮实现 M10 第一切片，不扩展到 M11 RunSnapshot、M08 Command Runtime 或 M09 Python Worker。

必须完成:

- 为 `cache::FingerprintBuilder` 增加可诊断校验路径。
- 明确 JSON canonicalization 规则，保证对象字段顺序不影响指纹。
- 明确浮点策略: 非有限浮点不得静默进入安全指纹。
- 增加 ExecutionPlan 语义指纹入口，纳入 graph/plan/node/pin/schema/type/adapter/mapping/topology。
- 加固 FileCacheStore: 损坏缓存不得被 `exists()` 误判为可用，`content_type` 必须 round-trip。
- 补齐单元测试与负例，所有新增和相关测试必须 100% 通过。

## 3. 功能覆盖率 95% 矩阵

本轮“功能覆盖率 95%”按 M10 第一切片功能矩阵统计，不等同于 lcov/gcov 行覆盖率。若未生成 coverage HTML，不得宣称行覆盖率达到 95%。

| 功能点 | 必须覆盖 | 状态 |
| --- | --- | --- |
| 同输入同指纹 | 字符串、整数、浮点、插件版本 | 必测 |
| 字段顺序无关 | 参数顺序、JSON 对象字段顺序 | 必测 |
| 语义变化改变指纹 | 参数值、插件版本、schema 版本、adapter/mapping、pin type | 必测 |
| 非法输入防御 | 空 key、空插件名、负 schema 版本、NaN/Infinity | 必测 |
| JSON canonicalization | object、array、string、integer、float、bool、null | 必测 |
| ExecutionPlan 语义指纹 | node/pin/edge/topological_order/version | 必测 |
| CacheStore round-trip | bytes + content_type | 必测 |
| CacheStore 防腐 | 截断、magic 错误、checksum 错误、损坏 exists | 必测 |
| 路径安全 | node name 路径组件消毒 | 必测 |
| Runtime 接口预留 | 不在 DAGExecutor 私有特判 cache | 审计 |

本轮至少覆盖 9/10 项；若少于 9 项，不得标记 M10 第一切片完成候选。

## 4. 测试 100% 约束

本轮“测试 100%”指:

- 本轮新增测试必须全部通过。
- `test_fingerprint` 和 `test_cache_store` 必须全部通过。
- 相关 runtime smoke 测试必须全部通过。
- GCC Release 与 MSVC Debug 至少跑定向门禁；收口前建议跑全量 CTest。
- 任何失败测试都必须修复或在报告中标记为阻塞，不能带红合入。

## 5. 非目标

- 不实现 M11 RunSnapshot 持久化。
- 不实现 M08 外部命令运行时。
- 不实现 M09 Python Worker。
- 不把 cache 命中逻辑写成 Runtime manifest id 特判。
- 不用任意 JSON 或巨型 `ParameterSet` 替代 Manifest/Schema/PinType 契约。

## 6. 实施切片

### S1. 指纹输入校验

- 新增 `FingerprintBuilder::validate()`。
- 新增 `FingerprintBuilder::finalize_checked()`。
- 空 key、空插件名、空 schema 名、负 schema 版本、非有限 double 返回结构化 `Status`。

### S2. JSON canonicalization

- 新增 `feed_json(domain, json)`。
- object 按 key 排序。
- array 保持顺序。
- number 按整数/浮点分流。
- 非有限浮点不进入 checked 指纹。

### S3. ExecutionPlan 语义指纹

- 新增 `fingerprint_execution_plan(plan)`。
- 纳入 `graph_id`、`version`、node/pin/edge/topological_order、adapter/mapping/input_mode/streaming_mode。
- 节点和边按稳定 ID 排序，拓扑序保持顺序。

### S4. FileCacheStore 防腐

- 文件格式保留 magic + checksum。
- 增加 content_type round-trip。
- `exists()` 必须校验可读且 checksum 正确。
- 损坏缓存返回 `kCacheCorrupt`，不得假阳性命中。

## 7. 验收命令

必须执行:

```powershell
cmake --build --preset gcc-release --target test_fingerprint test_cache_store
ctest --test-dir build/gcc-release -R "test_fingerprint|test_cache_store|test_execution_plan_runtime" --output-on-failure --timeout 120
cmake --build --preset msvc-debug --config Debug --target test_fingerprint test_cache_store
ctest --test-dir build/msvc-debug -C Debug -R "test_fingerprint|test_cache_store|test_execution_plan_runtime" --output-on-failure --timeout 120
```

建议执行:

```powershell
ctest --test-dir build/gcc-release --output-on-failure --timeout 300
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 300
```

覆盖率报告若可用:

```powershell
cmake --preset gcc-coverage
cmake --build --preset gcc-coverage
ctest --test-dir build/gcc-coverage --output-on-failure --timeout 300
cmake --build build/gcc-coverage --target coverage
```

若本机缺少 lcov/genhtml 或 coverage target 不可用，只能报告 coverage-instrumented 测试结果，不得宣称 95% 行覆盖率。

## 8. 评审关注点

- 是否漏掉影响声纳方程复现的物理语义字段。
- 是否把 JSON 字段顺序当成语义。
- 是否把 NaN/Infinity 静默写入 cache key。
- 是否在 Runtime 中绕过 Manifest/Schema/PinType。
- 损坏缓存是否会被误判命中。
- cache key 是否能被 M11 RunSnapshot 审计。

## 9. 本轮执行结果

执行日期: 2026-06-19

已完成:

- `FingerprintBuilder` 新增 `validate()` 与 `finalize_checked()`，非法 key、非有限 double、空插件版本、非法 schema 版本会返回可诊断 `Status`。
- 新增 JSON canonicalization 入口 `feed_json(domain, json)`，object 字段顺序不影响指纹，array 顺序仍保留语义。
- 新增 `fingerprint_execution_plan(plan)`，纳入 plan/node/pin/edge/topological_order、schema、type、adapter、mapping、input/streaming mode 等语义字段。
- `FileCacheStore` 升级为 `OOC1` 文件格式，保存并读取 `content_type`。
- `FileCacheStore::exists()` 现在会校验 magic/checksum/长度，损坏缓存不再被误判为命中。
- `Result<T>` 增加从完整 `Status` 构造错误的工厂，并防止误传 `Status::Ok()` 形成矛盾状态。
- AGENTS 思想钢印已新增 Coverage/Test Completeness Gate，要求区分功能覆盖率、测试通过率和行覆盖率。

功能覆盖矩阵:

| 功能点 | 结果 |
| --- | --- |
| 同输入同指纹 | 已覆盖 |
| 字段顺序无关 | 已覆盖 |
| 语义变化改变指纹 | 已覆盖 |
| 非法输入防御 | 已覆盖 |
| JSON canonicalization | 已覆盖 |
| ExecutionPlan 语义指纹 | 已覆盖 |
| CacheStore round-trip | 已覆盖 |
| CacheStore 防腐 | 已覆盖 |
| 路径安全 | 已覆盖 |
| Runtime 接口预留 | 已审计，未引入 Runtime 私有 cache 特判 |

本轮 M10 第一切片功能矩阵覆盖: 10/10。满足本方案定义的 95% 功能覆盖门槛。

测试结果:

```powershell
cmake --build --preset gcc-release --target test_result test_fingerprint test_cache_store
ctest --test-dir build/gcc-release -R "test_result|test_fingerprint|test_cache_store|test_execution_plan_runtime" --output-on-failure --timeout 120
cmake --build --preset msvc-debug --config Debug --target test_result test_fingerprint test_cache_store
ctest --test-dir build/msvc-debug -C Debug -R "test_result|test_fingerprint|test_cache_store|test_execution_plan_runtime" --output-on-failure --timeout 120
cmake --build --preset gcc-release
ctest --test-dir build/gcc-release --output-on-failure --timeout 300
cmake --build --preset msvc-debug --config Debug
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 300
cmake --preset gcc-coverage
cmake --build --preset gcc-coverage --target test_result test_fingerprint test_cache_store
ctest --test-dir build/gcc-coverage -R "test_result|test_fingerprint|test_cache_store|test_execution_plan_runtime" --output-on-failure --timeout 120
```

结果:

- GCC Release 全量 CTest: 39/39 passed。
- MSVC Debug 全量 CTest: 39/39 passed。
- GCC coverage-instrumented 定向门禁: 4/4 passed。
- 测试通过率: 声明门禁内 100% 通过。

覆盖率说明:

- `cmake --preset gcc-coverage` 成功配置并明确提示 `lcov/genhtml 未安装 — 覆盖率报告不可用`。
- `cmake --build build/gcc-coverage --target coverage` 失败，原因为未生成 `coverage` target。
- 因此本轮不宣称 lcov/gcov 行覆盖率达到 95%；只声明 M10 第一切片功能矩阵覆盖 10/10，测试门禁 100% 通过。

未完成/后移:

- M10 尚未把缓存命中写入正式 Runtime 执行路径；当前只完成可审计指纹与 FileCacheStore 防腐基础。
- M11 RunSnapshot 对 cache key/cache hit 的持久化记录后移到 M11。
- M08/M09 外部命令与 Python Worker 仍后移。
