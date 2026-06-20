# M09.4 Python RunSnapshot 同步方案

日期：2026-06-20
目标里程碑：M09 Python Worker Bridge / M11 RunSnapshot 同步切片
切片编号：M09.4
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景事实

M09.3 已完成 Python 环境解析、并行环境隔离和 artifact descriptor 回写。但 M11 文档仍明确保留了 M09 专属事实字段缺口：Python 环境、脚本依赖、pipe contract 和 artifact descriptor 尚未稳定进入 RunSnapshot。

如果直接进入 M12 控制流，Python 节点一旦出现在循环、参数扫描或反演子工作流里，审计会只能看到“某个 Python 节点执行了”，看不到实际解释器、环境指纹、worker 脚本、pipe 契约和文件型输出 descriptor。

## 2. 本切片目标

| 编号 | 工作项 | 验收 |
| --- | --- | --- |
| P01 | RunContext 新增通用 node provenance attributes | 任意 adapter 可给节点追加审计事实，不让 Runtime 依赖 Python |
| P02 | Runtime snapshot 写入节点 attributes | RunSnapshot 的 `nodes[].attributes` 可看到 adapter 专属事实 |
| P03 | Runtime cache artifact 保存/恢复 node attributes | cache hit 跳过 executor 时仍能恢复 Python provenance facts |
| P04 | Python executor 写入 M09 专属 facts | 记录 environment id/fingerprint、解释器、脚本、pipe contract、artifact descriptor |
| P05 | 提供 Python effective cache identity helper | 可把 env/script/pipe/args 纳入 `PlanNode::adapter_id`，避免环境变化误命中 cache |
| P06 | 补 RunSnapshot 回归测试 | 普通执行和 cache hit 均可审计 Python facts |

## 3. 防御性约束

- Runtime 只能提供通用 attributes 通道，不能包含 Python 专用 include。
- Python provenance 不记录原始环境变量值，只记录 `environment_id` 和稳定 fingerprint。
- cache hit 不能只恢复 payload，也必须恢复 provenance attributes。
- artifact descriptor 必须进入 snapshot 输出摘要的 `artifact_uri`，不能只停留在 `RunContext` payload。
- 兼容旧的 `cache_identity`，但生产推荐使用 effective cache identity。

## 4. 非目标

- 不扩展 RunSnapshot schema version。
- 不做 Python 包版本自动枚举。
- 不做 Conda/venv 自动发现。
- 不实现 M12 控制流。
- 不拍定水声物理专属字段。

## 5. 验证命令

```powershell
D:\cmake\bin\cmake.EXE --build build/gcc-debug --target test_python_worker test_execution_plan_runtime -j 8
ctest --test-dir build/gcc-debug -R "test_python_worker|test_execution_plan_runtime" --output-on-failure --timeout 240

D:\cmake\bin\cmake.EXE --build build/gcc-debug -j 8
ctest --test-dir build/gcc-debug --output-on-failure --timeout 240

D:\cmake\bin\cmake.EXE --build build/gcc-release -j 8
ctest --test-dir build/gcc-release --output-on-failure --timeout 240

D:\cmake\bin\cmake.EXE --build build/msvc-debug --config Debug --parallel 8
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 240
```

## 6. 完成判定

M09.4 完成后，Python Worker 节点在 RunSnapshot 中至少可追溯：

- `python.environment_id`
- `python.environment_fingerprint`
- `python.python_executable`
- `python.worker_script`
- `python.pipe.*`
- `python.effective_cache_identity`
- `python.output.<pin>.encoding/path/dtype/shape`

这为 M12 控制流中的每轮迭代审计打底。

## 7. 实施结果回写

实施时间：2026-06-20
实现提交范围：M09.4 Python Worker 与 Runtime RunSnapshot/cache provenance 同步

### 7.1 已完成

- `RunContext` 新增通用 node provenance attributes API：
  - `set_node_provenance_attribute`
  - `merge_node_provenance_attributes`
  - `node_provenance_attributes`
  - `all_node_provenance_attributes`
  - `clear_node_provenance_attributes`
- `DAGExecutor` 自动 RunSnapshot 写出前会把 node provenance attributes 合并到 `nodes[].attributes`。
- Runtime node cache artifact schema 升级为 v2，写入节点输出 payload 时同步写入 node provenance attributes。
- Runtime cache hit restore 时恢复 payload 和 node provenance attributes，避免跳过 executor 后审计事实丢失。
- RunSnapshot 输出摘要识别 DataRef descriptor，文件型输出写入 `OutputDigest::artifact_uri`，content type 标记为 `application/vnd.openocean.data-ref+json`。
- Python Worker 新增 `python_worker_effective_cache_identity(spec)`，将 base cache identity、环境 fingerprint、解释器、worker 脚本、args 和 pipe contract 纳入稳定 digest。
- Python executor 写入以下节点 attributes：
  - `python.protocol`
  - `python.cache_identity`
  - `python.effective_cache_identity`
  - `python.environment_id`
  - `python.environment_fingerprint`
  - `python.python_executable`
  - `python.worker_script`
  - `python.argument_count`
  - `python.output_pin_id`
  - `python.pipe.*`
  - `python.output.<pin>.*`
- Python cache identity 校验兼容旧 `cache_identity`，同时接受新的 effective cache identity；生产推荐使用 effective identity 作为 `PlanNode::adapter_id`。

### 7.2 新增/扩展测试

- `PythonWorkerSpec: effective cache identity includes environment facts`
- `PythonWorkerBridge: writes artifact descriptor payload into RunContext` 扩展为校验 RunSnapshot Python attributes 和 artifact uri。
- `PythonWorkerBridge: cache hit restores Python provenance facts into RunSnapshot`

### 7.3 验证结果

已通过：

```powershell
D:\cmake\bin\cmake.EXE --build build/gcc-debug --target test_python_worker test_execution_plan_runtime -j 8
ctest --test-dir build/gcc-debug -R "test_python_worker|test_execution_plan_runtime" --output-on-failure --timeout 240 -V
# test_python_worker: All tests passed (145 assertions in 24 test cases)
# test_execution_plan_runtime: All tests passed (257 assertions in 19 test cases)

D:\cmake\bin\cmake.EXE --build build/gcc-debug -j 8
ctest --test-dir build/gcc-debug --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 42

D:\cmake\bin\cmake.EXE --build build/gcc-release -j 8
ctest --test-dir build/gcc-release --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 42

D:\cmake\bin\cmake.EXE --build build/msvc-debug --config Debug --parallel 8
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 42

D:\cmake\bin\cmake.EXE --build build/gcc-coverage --target test_python_worker test_execution_plan_runtime -j 8
ctest --test-dir build/gcc-coverage -R "test_python_worker|test_execution_plan_runtime" --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 2
```

覆盖率说明：本机仍未安装 `lcov/genhtml`，未生成数字化 HTML 覆盖率报告；coverage 构建下相关测试已通过。

### 7.4 未纳入边界

- 不自动枚举 Python pip/conda 包版本。
- 不自动发现虚拟环境。
- 不把 Python 原始环境变量值写入 RunSnapshot。
- 不扩展 RunSnapshot schema version。
- 不实现 M12 控制流；本切片只是为控制流中的 Python 节点审计打底。

### 7.5 收口结论

M09.4 已完成 Python Worker 与 RunSnapshot/cache provenance 的同步闭环。现在 Python 节点无论是正常执行还是 Runtime cache hit 跳过 executor，都能在 RunSnapshot 中保留环境、pipe、脚本、cache identity 和 artifact descriptor 事实。

这满足进入 M12 控制流前的审计前置条件：后续循环/参数扫描/子工作流中出现 Python 节点时，每轮运行可以追溯到具体 Python 执行环境和输出 artifact。
