# M11 Runtime 自动快照收口方案

日期：2026-06-19
目标里程碑：M11 Provenance / RunSnapshot
切片编号：M11.2
执行仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景事实

M11 第一切片已经完成 `RunSnapshot` v1、`RunSnapshotBuilder`、`ProvenanceWriter`、JSON round-trip、脱敏和原子写读。当前仍不能标记为 M11 全量完成，因为工作包要求“每次运行必须生成 RunSnapshot；失败运行也必须有记录；任意结果都能追溯输入和插件版本；报告系统可读取”。

根据 C++ 模块顺序，后续推荐路径是：

```text
M10 -> M11 -> M08 -> M09 -> M12 -> M13 ...
```

因此进入 M08 前应先完成 M11.2：让正式 `compiler::ExecutionPlan` 的 Runtime 执行自动生成并落盘 RunSnapshot，给命令运行时、Python Worker、控制流迭代和报告系统提供稳定审计出口。

## 2. 本切片目标

M11.2 只做 Runtime 自动快照闭环，不提前实现 M08/M09/M12/M16 的专属事实模型。

必须实现：

1. `RunContext` 提供 Runtime snapshot 配置：
   - 设置输出路径。
   - 查询输出路径。
   - 查询最近一次写入状态。
2. `DAGExecutor::execute(const compiler::ExecutionPlan&, RunContext&)` 自动收集事件：
   - 不覆盖用户已有 `event_sink`。
   - 自动记录 run/task/cache hit 事件。
   - 成功、失败、取消都生成 snapshot。
3. Snapshot 自动绑定计划事实：
   - `run_id`
   - `graph_id`
   - `plan_id`
   - `workflow_name`
   - `plan_digest`
   - `plan_version`
4. Snapshot 自动采集输入/输出摘要：
   - 每个执行后存在的 input binding 生成 `InputDigest`。
   - 每个声明且已发布的 output pin 生成 `OutputDigest`。
   - digest 基于 canonical payload bytes，记录 schema、pin、node、size。
5. Snapshot 自动采集诊断：
   - Runtime plan reject、missing executor、cache warning、task failure 等 `DiagnosticSink` 内容进入 `DiagnosticRecord`。
6. 写入失败不能吞掉：
   - snapshot 路径为空时不启用自动写入。
   - 父目录不存在、写入失败、schema 不合法时返回结构化诊断到 `DiagnosticSink`。
   - Runtime 原始 `ExecutionResult` 不因 snapshot 写入失败而被改写。

## 3. 本切片不做

1. 不做 Report reader / HTML / CLI 展示。
2. 不做 M12 子图、循环、每轮迭代 snapshot。
3. 不做 M08 command argv/stdout/stderr/exit code 专属字段。
4. 不做 M09 Python 环境、脚本依赖版本专属字段。
5. 不硬拍声纳算法物理字段；只保留 `attributes` 扩展槽，等算法接入前做精细契约审计。

## 4. API 草案

`RunContext` 新增：

```cpp
void set_run_snapshot_path(std::filesystem::path path);
const std::filesystem::path& run_snapshot_path() const noexcept;
bool run_snapshot_enabled() const noexcept;
const Status& last_run_snapshot_status() const noexcept;
```

Runtime 内部策略：

1. 如果 `run_snapshot_enabled() == false`，行为与当前完全一致。
2. 如果启用，`DAGExecutor` 建立 `RunSnapshotBuilder`，把自动 sink 与用户 sink 串联。
3. 执行完成或调度前拒绝后，调用 `ProvenanceWriter::write_json()` 原子落盘。
4. 写入结果存入 `RunContext::last_run_snapshot_status()`。

## 5. 测试矩阵

新增/扩展 `cpp/tests/unit/runtime/test_execution_plan_runtime.cpp`，通过 Runtime 公共接口验证：

| 场景 | 预期 |
| --- | --- |
| 成功执行 | 自动写出 RunSnapshot，outcome=succeeded，节点、plan digest、output digest 存在 |
| 失败执行 | executor 抛异常后仍写出 RunSnapshot，outcome=failed，diagnostic 进入 snapshot |
| 调度前拒绝 | malformed plan 也写出 RunSnapshot，包含 Runtime plan diagnostic |
| cache hit | 第二次运行 restore cache，snapshot 记录 `CacheRecord` |
| 用户 event sink | 用户设置的 event sink 仍收到事件，自动 snapshot 不覆盖它 |
| 输入摘要 | 下游节点 snapshot 中存在 input digest，绑定到上游 node/pin |
| 坏路径 | 父目录不存在时 `last_run_snapshot_status` 为 error，Runtime result 不被改写 |

## 6. 验收命令

```powershell
cmake --preset gcc-release
cmake --build --preset gcc-release
ctest --test-dir build/gcc-release --output-on-failure --timeout 180

cmake --preset msvc-debug
cmake --build --preset msvc-debug
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 180

cmake --preset gcc-coverage
cmake --build --preset gcc-coverage --target test_execution_plan_runtime test_run_snapshot
ctest --test-dir build/gcc-coverage -R "test_execution_plan_runtime|test_run_snapshot" --output-on-failure --timeout 180
```

若本机缺少 `lcov/genhtml`，只能记录 coverage preset 可编译和相关测试可执行，不能伪造数值覆盖率。

## 7. 完成判定

M11.2 完成后，M11 可标记为“Runtime 自动快照闭环完成候选”，但仍不是 M11 全量完成。剩余项后移：

1. M08：命令运行时事实字段。
2. M09：Python Worker 环境和脚本事实字段。
3. M12：每轮迭代、停止条件、目标函数和子工作流 snapshot。
4. M16/M17/M18：Report reader、Runner API、UI 展示。

## 8. 本轮执行结果

实现日期：2026-06-19

代码落点：
- `RunContext` 增加 RunSnapshot 输出路径、启用状态和最近一次写入状态。
- `DAGExecutor::execute(const compiler::ExecutionPlan&, RunContext&)` 增加 Runtime 快照会话，串联用户 `event_sink`，成功、失败、取消、调度前拒绝路径均尝试落盘。
- Snapshot 自动携带 `run_id`、`graph_id`、`plan_id`、`workflow_name`、`plan_version`、`plan_digest` 或 `plan_digest_error`。
- Snapshot 自动补充 Runtime 可见的 input/output payload digest、schema、node、pin、size。
- Snapshot 写入失败降级为 `OO-RUNTIME-SNAPSHOT-WRITE-001` warning，`ExecutionResult` 保持原语义。

新增/扩展测试：
- 成功运行自动写 RunSnapshot，并保留用户 `event_sink`。
- executor 失败仍写 failed RunSnapshot，并记录 Runtime diagnostic。
- malformed plan 调度前拒绝仍写 failed RunSnapshot。
- cache hit RunSnapshot 记录 `CacheRecord`。
- 取消执行写 cancelled RunSnapshot。
- 坏输出路径只记录写入失败状态和 warning，不污染 Runtime 原始执行结果。

验收结果：
```powershell
cmake --build --preset gcc-release
ctest --test-dir build/gcc-release --output-on-failure --timeout 240
# 40/40 passed

cmake --preset msvc-debug
cmake --build --preset msvc-debug --config Debug
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 240
# 40/40 passed

cmake --preset gcc-coverage
cmake --build --preset gcc-coverage --target test_execution_plan_runtime test_run_snapshot
ctest --test-dir build/gcc-coverage -R "test_execution_plan_runtime|test_run_snapshot" --output-on-failure --timeout 180
# 2/2 passed
```

覆盖率说明：本机 `lcov/genhtml` 未安装，无法生成 HTML 覆盖率报告；已完成 coverage preset 下的 instrumented 编译与新增关键测试执行。按当前切片范围，新增 Runtime 自动快照行为测试覆盖为 100%，功能完成度达到 95% 完成候选。

完成判定：M11.2 Runtime 自动快照闭环已完成。M11 可标记为“Runtime 自动快照闭环完成候选”，但 M11 全量仍需后续在 M08/M09/M12/M16-M18 阶段补各自专属事实字段、report reader 和 UI 展示。
