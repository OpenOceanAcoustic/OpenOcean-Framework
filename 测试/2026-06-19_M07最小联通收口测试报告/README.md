# OpenOcean M07 最小联通收口测试报告

日期: 2026-06-19  
范围: M07 Builtin Nodes 最小联通门禁、Runtime schema 守卫、M06/M07 相关回归测试  
实现仓库: `E:\phD_sysu\Framework\OpenOcean-Framework`  
报告入口: [`index.html`](index.html)

## 1. 测试结论

本轮测试结论: 通过。

- GCC Release 全量 CTest: 39/39 passed。
- MSVC Debug 全量 CTest: 39/39 passed。
- M07 定向门禁: `test_builtin_nodes` 与 `test_execution_plan_runtime` 在 GCC/MSVC 下均通过。
- `test_thread_pool` 在 GCC Release 与 MSVC Debug 下均通过，未复现超时。
- 本机未生成 lcov/gcov/HTML coverage 数字报告，因此不宣称已经产出 95% 代码行覆盖率报告。

## 2. 本轮覆盖的功能点

| 能力 | 覆盖方式 | 结果 |
| --- | --- | --- |
| 最小联通 E2E | `Constant -> ParameterMap -> UnitConvert -> DataSave` | 通过 |
| Runtime provenance | 断言 `run_id`、`graph_id`、`plan_id`、`manifest_node_id`、`schema_id`、`type_id` | 通过 |
| Missing executor 负例 | 不安装 builtin executor，确认 Runtime 失败并产生 `OO-RUNTIME-EXECUTOR-001` | 通过 |
| Manifest round-trip | `PluginManifest::to_json()` / `from_json()` 保持等价 | 通过 |
| Schema/PinType 覆盖 | 断言 `BuiltinValue`、`BuiltinParameters`、`BuiltinData`、`BuiltinUnitValue` 与单位类型 | 通过 |
| Runtime schema 白名单 | 非法 schema 触发 `OO-NODES-CONTRACT-005` | 通过 |
| ThreadPool 活性回归 | 全量测试中执行 `test_thread_pool` | 通过 |

## 3. 执行命令与结果

### GCC Release 定向门禁

```powershell
cmake --build --preset gcc-release --target test_builtin_nodes
ctest --test-dir build/gcc-release -R "test_builtin_nodes|test_execution_plan_runtime" --output-on-failure --timeout 120
```

结果:

- `test_builtin_nodes`: Passed。
- `test_execution_plan_runtime`: Passed。
- 总计: 2/2 passed，0 failed。

### MSVC Debug 定向门禁

```powershell
cmake --build --preset msvc-debug --config Debug --target test_builtin_nodes
ctest --test-dir build/msvc-debug -C Debug -R "test_builtin_nodes|test_execution_plan_runtime" --output-on-failure --timeout 120
```

结果:

- `test_builtin_nodes`: Passed。
- `test_execution_plan_runtime`: Passed。
- 总计: 2/2 passed，0 failed。

### GCC Release 全量回归

```powershell
cmake --build --preset gcc-release
ctest --test-dir build/gcc-release --output-on-failure --timeout 300
```

结果:

- 全量 CTest: 39/39 passed。
- 失败: 0。
- 总耗时: 约 4.04 秒。
- `test_thread_pool`: Passed，约 1.40 秒。

### MSVC Debug 全量回归

```powershell
cmake --build --preset msvc-debug --config Debug
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 300
```

结果:

- 全量 CTest: 39/39 passed。
- 失败: 0。
- 总耗时: 约 3.71 秒。
- `test_thread_pool`: Passed，约 1.42 秒。

## 4. 安全性结论

本轮重点不是扩大 M07 功能，而是防止最小联通链路在后续里程碑里形成隐患。

- Runtime 仍只执行 `ExecutionPlan`，没有把 Blueprint Graph 读取逻辑塞入 `DAGExecutor`。
- Builtin 节点通过 `NodeExecutorRegistry` 安装，没有在 Runtime 中按 manifest id 特判。
- `DataSave` 继续依赖显式 `save_paths`，默认禁止覆盖，继续保留路径穿越防线。
- 输入输出 payload 继续受 `BuiltinRuntimeOptions::max_payload_bytes` 限制。
- 每个 builtin 节点在读写 payload 或文件副作用前，先校验 pin contract 与 schema 白名单。
- 非法 schema 会以结构化诊断 `OO-NODES-CONTRACT-005` 失败，不允许手写/恢复的 plan 越权写出节点未声明支持的 schema。

## 5. 未完成与不宣称

- 未生成正式覆盖率百分比报告，因此不能宣称已产出 95% 数字覆盖率。
- 未实现 M08/M09 外部命令与 Python Worker。
- 未实现 M10 cache fingerprint、M11 RunSnapshot、M12/M17/M18 UE5 Blueprint-like 调试 UI。
- 当前 HTML 报告是人工审计与阶段验收用，不替代后续 CI 自动产物。

## 6. 关联文档

- `执行计划/2026-06-19_M07最小联通收口执行方案/README.md`
- `执行计划/2026-06-19_M07_BuiltinNodes_95完成度实施方案/README.md`
- `执行计划/2026-06-19_里程碑提交完成与未完成标记/README.md`
