# M11 RunSnapshot 第一切片执行方案

日期：2026-06-19
目标里程碑：M11 Provenance / RunSnapshot
执行仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 文档事实

依据 `当前/智能体工作包/C++模块/M11_cpp_provenance_runsnapshot.md`，M11 的职责是：

1. 每次运行必须生成 `RunSnapshot`，失败运行也必须有记录。
2. 记录 graph、inputs、plugins、environment、cache、logs、output digest，保证审计和复现实验链路。
3. 上游依赖 M02、M05、M06、M10；当前 M10 已完成 Runtime node-level cache 收口候选。
4. 敏感字段必须脱敏，不能把 token、password、secret、api_key、credential 等信息写入 provenance。
5. 不负责 UI 细节、大规模跨模块重构、临时污染 public API，也不能绕过 schema/type/runtime/error 边界。
6. 声纳方向的补充约束是：RunSnapshot 后续必须能承载声纳方程链路事实，包括 Source、Environment、Propagation、Noise、Reverb、Receiver、Synthesis、Processing 等角色、物理假设、环境摘要、轨迹、随机种子、不确定性、cache hit 与 artifact digest。

## 2. 当前切片边界

第一切片先实现可落地、可测试、可扩展的 RunSnapshot 基座，不在本切片补完整 UI 报告和所有声纳物理字段。

### 必须实现

1. 新增 `openocean::provenance` 模块。
2. 定义稳定的 `RunSnapshot` v1 schema：
   - `RunMetadata`
   - `NodeExecutionRecord`
   - `DiagnosticRecord`
   - `CacheRecord`
   - `EnvironmentSnapshot`
   - `InputDigest`
   - `OutputDigest`
3. 新增 `RunSnapshotBuilder`：
   - 接收 `runtime::ExecutionEvent`。
   - 接收 `diagnostics::DiagnosticSink` 快照。
   - 记录 `kRunStarted`、`kRunCompleted`、`kRunFailed`、`kRunCancelled`。
   - 记录 `kTaskStarted`、`kTaskCompleted`、`kTaskFailed`、`kTaskCancelled`、`kTaskSkippedByCache`。
   - 从 `kTaskSkippedByCache` 的 message 中保留 M10 cache key。
4. 新增 JSON round-trip：
   - `to_json/from_json` 覆盖所有 v1 字段。
   - 缺字段时按防御性默认值处理。
   - schema version 不匹配时保留版本信息并允许 reader 返回结构化错误。
5. 新增 `ProvenanceWriter`：
   - 使用 `resource::AtomicFileWriter` 原子写入 JSON。
   - 支持从 JSON 文件读取回 `RunSnapshot`。
   - 写入路径为空、父目录不存在、JSON 非对象等情况必须返回 `Status`/`Result`，不能抛异常穿透。
6. 新增脱敏策略：
   - 环境字段名包含 `password`、`secret`、`token`、`api_key`、`apikey`、`credential` 时，值写为 `<redacted>`。
   - 保留字段名，避免审计链路断裂。
7. 接入 M10 事实源：
   - cache hit 以 `CacheRecord{node_id, cache_key, outcome}` 记录。
   - Runtime cache 恢复失败、读失败、写失败等诊断通过 `DiagnosticRecord` 记录 M10 诊断 code。

### 本切片不做

1. 不实现 UI/HTML 报告系统。
2. 不实现 M12 子图、循环、控制流的 provenance 语义。
3. 不实现 M08/M09 外部进程 sandbox 的完整环境快照。
4. 不强行捏造声纳物理字段；先保留 `domain_roles`、`capabilities`、`physical_assumptions`、`artifacts` 等可扩展槽位，等 M12/M13/M17/M18 合同稳定后填实。
5. 不承诺数值行覆盖率，除非本机安装 `lcov/genhtml`；必须至少跑过 GCC/MSVC 全量测试和 coverage preset 的可用门禁。

## 3. 防御性编程约束

1. Public API 不接受不完整运行事实后静默成功；缺少 run id、非法时间戳、非法 schema version 必须可诊断。
2. Event Builder 必须容忍乱序、重复和缺失事件：
   - 只收到 completed 没收到 started 时，也要生成节点记录。
   - 重复 cache hit 不得生成互相矛盾的节点状态。
   - failed/cancelled 状态优先级高于 completed。
3. Writer 必须原子写，不允许半截 JSON 成为正式文件。
4. Reader 必须捕获文件不存在、无法打开、parse error、schema error。
5. Diagnostic 转储必须保留 severity、code、message、node_id、pin_id、field_path、suggestion。
6. Sensitive redaction 必须大小写不敏感。

## 4. 测试矩阵

新增 `cpp/tests/unit/provenance/test_run_snapshot.cpp`，要求测试覆盖：

| 场景 | 预期 |
| --- | --- |
| 成功运行事件 | snapshot 标记 succeeded，节点 started/completed 完整 |
| 失败运行事件 | snapshot 标记 failed，失败节点和 diagnostic 均可审计 |
| cache hit | `kTaskSkippedByCache` 生成 `CacheRecord` 并记录 cache key |
| 脱敏 | password/token/secret/api_key 等环境值写为 `<redacted>` |
| JSON round-trip | `nlohmann::json -> RunSnapshot -> json` 保持语义 |
| writer/read | 原子写入后可读取，非法路径/坏 JSON 返回错误 |
| 乱序事件 | 没有 started 的 completed 仍能生成节点记录 |

## 5. 预期文件变更

实现仓库：

1. `cpp/include/openocean/provenance/run_snapshot.hpp`
2. `cpp/include/openocean/provenance/provenance_writer.hpp`
3. `cpp/src/provenance/run_snapshot.cpp`
4. `cpp/src/provenance/provenance_writer.cpp`
5. `cpp/tests/unit/provenance/test_run_snapshot.cpp`

docs 仓库：

1. `执行计划/2026-06-19_M11_RunSnapshot第一切片执行方案/README.md`
2. `执行计划/README.md`

## 6. 验收命令

```powershell
cmake --preset gcc-release
cmake --build --preset gcc-release
ctest --test-dir build/gcc-release --output-on-failure --timeout 180

cmake --preset msvc-debug
cmake --build --preset msvc-debug
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 180

cmake --preset gcc-coverage
cmake --build --preset gcc-coverage --target test_run_snapshot
ctest --test-dir build/gcc-coverage -R "test_run_snapshot" --output-on-failure --timeout 180
```

若本机缺少 `lcov/genhtml`，记录为“coverage preset 可编译/可执行，但无法生成 HTML 覆盖率报告”，不能伪造覆盖率数值。

## 7. 完成判定

本切片完成后，M11 可以标记为“第一切片完成候选”，但不是 M11 全量完成。剩余项包括：

1. RunSnapshot 与完整 graph/plan digest 的强绑定。
2. 输入/输出 artifact digest 自动采集。
3. 插件版本、物理假设、声纳链路角色的完整自动注入。
4. Report reader / CLI / UI 展示。
5. M12 子图、循环、控制流 provenance 语义。

## 8. 本轮执行结果

状态：M11 Provenance / RunSnapshot 第一切片完成候选。

实际完成：

1. 新增 `openocean::provenance` 模块。
2. 新增 `RunSnapshot` v1 数据结构，覆盖 metadata、environment、nodes、diagnostics、cache_records、inputs、outputs、attributes。
3. 新增 `RunSnapshotBuilder`，可从 `runtime::ExecutionEvent` 记录 run/task/cache hit 事实，并可从 `DiagnosticSink` 采集结构化诊断。
4. 新增敏感环境字段脱敏，覆盖 `password`、`secret`、`token`、`api_key`、`apikey`、`credential`，大小写不敏感。
5. 新增 JSON round-trip。
6. 新增 `ProvenanceWriter`，使用 `AtomicFileWriter` 原子写入，并提供 JSON reader。
7. 新增防御性测试，覆盖成功运行、失败诊断、cache hit、脱敏、round-trip、原子写读、非法 schema/缺 run_id、乱序事件、多线程事件写入。

验证结果：

```powershell
cmake --build --preset gcc-release
# 通过

ctest --test-dir build/gcc-release --output-on-failure --timeout 180
# 40/40 passed

cmake --preset msvc-debug
cmake --build --preset msvc-debug
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 180
# 40/40 passed

cmake --preset gcc-coverage
# 通过；提示 lcov/genhtml 未安装，无法生成覆盖率报告

cmake --build --preset gcc-coverage --target test_run_snapshot
ctest --test-dir build/gcc-coverage -R "test_run_snapshot" --output-on-failure --timeout 180
# 1/1 passed
```

覆盖率说明：

1. 本机缺少 `lcov/genhtml`，无法生成可信数值覆盖率报告。
2. 本切片新增的 `test_run_snapshot` 已覆盖新增 public API 的成功路径、失败路径、异常输入路径、并发事件路径和 JSON 持久化路径。
3. 未伪造 95% 或 100% 数值；当前可事实标记为“行为测试闭环，数值覆盖率工具缺失”。
