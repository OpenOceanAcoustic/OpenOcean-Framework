# OpenOcean M07 最小联通收口执行方案

日期: 2026-06-19  
适用范围: M07 Builtin Nodes 最小联通门禁  
实现仓库: `E:\phD_sysu\Framework\OpenOcean-Framework`  
文档仓库: `E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景

当前 M07 已经具备内置节点注册表、Runtime adapter、单节点/局部链路测试，以及一条 `Constant -> UnitConvert -> DataSave` 的端到端 smoke workflow。  
但按 `2026-06-19_M07_BuiltinNodes_95完成度实施方案` 的退出标准，当前还需要把分散测试收束成一个正式最小联通门禁。

本轮目标不是扩展到 M10/M11/M08/M09，也不是提前实现完整 UE5 Blueprint 调试系统，而是把 M07 的最小自举链路固定为可编译、可执行、可诊断、可审计的一条硬门禁。

## 2. 本轮必须完成

### S1. 正式最小联通 E2E

新增一个只使用内置节点的端到端测试:

```text
Constant
  -> ParameterMap
  -> UnitConvert
  -> DataSave
```

验收要求:

- Graph 必须通过 `GraphCompiler` 编译为 `ExecutionPlan v0`。
- Runtime 必须通过 `NodeExecutorRegistry` 安装 builtin adapter 后执行。
- 不允许在 `DAGExecutor` 里按 manifest id 特判 builtin。
- 输出文件必须真实写出，并验证单位转换结果。
- 中间数据必须保留 canonical node/pin/schema/type 读写契约。

### S2. Builtin smoke workflow provenance 断言

同一个 E2E 测试必须收集 Runtime event，并断言:

- `run_id`
- `graph_id`
- `plan_id`
- `node_id`
- `manifest_node_id`
- `schema_id`
- `type_id`

`adapter_id` 和 `dataset_mapping_id` 对 M07 builtin memory 节点不是必填能力；本轮要求事件字段存在且不会污染为外部 adapter/mapping。后续 DataLoad 接入正式 adapter/mapping 时再扩展为强断言。

### S3. Builtin missing executor 负例

新增一个 builtin workflow 专项负例:

```text
GraphCompiler succeeds
Runtime does not install builtin executors
DAGExecutor returns failure + diagnostic
```

验收要求:

- 失败必须出现在 Runtime，不是 Compiler。
- 诊断必须包含 `OO-RUNTIME-EXECUTOR-001`。
- 失败事件必须定位到缺 executor 的 builtin node。

### S4. Builtin manifest/schema/pintype round-trip

新增稳定性断言:

- `builtin_plugin_manifest().to_json()` 后 `PluginManifest::from_json()` 不丢 node/schema/capability。
- `builtin_schemas()` 覆盖 `BuiltinValue`、`BuiltinParameters`、`BuiltinData`、`BuiltinUnitValue`。
- `builtin_pin_types()` 覆盖参数、通用数据、米/千米等最小单位类型。
- `ParameterMap` manifest 必须显式声明它可输出 `BuiltinUnitValue`，否则最小联通链路虽然能跑，但 manifest 无法描述该能力。

### S5. Runtime builtin schema 白名单守卫

为避免后续由外部工具或缓存/快照系统直接恢复 `ExecutionPlan` 时绕过 manifest 语义，本轮新增 runtime 层守卫:

- 每个 builtin 节点在读写 payload 或触发文件系统副作用前，先校验 pin contract 是否完整。
- 每个 builtin 节点按自身 manifest 能力校验输入/输出 schema 白名单。
- 非法 schema 必须返回结构化诊断 `OO-NODES-CONTRACT-005`。
- `Constant` 的通用固定 payload 能力必须在 manifest 中显式覆盖 `BuiltinData`、`BuiltinParameters`、`BuiltinUnitValue`，避免“测试能跑但 manifest 描述不出来”的偏移。

## 3. 生产安全约束

- 不允许扩大 Runtime 特权: Runtime 只执行 `ExecutionPlan`，不读取 Blueprint Graph。
- 不允许任意路径写入: `DataSave` 继续要求显式 `save_paths`，默认禁止覆盖和父路径穿越。
- 不允许任意大 payload: 继续使用 `BuiltinRuntimeOptions::max_payload_bytes` 限制输入输出。
- 不允许隐式 schema 绕过: 图中的每个 pin 必须声明 schema/type，Compiler 必须校验连接类型。
- 不允许手写或恢复的 `ExecutionPlan` 越权写出 builtin 节点未声明支持的 schema。
- 不允许把 cache、RunSnapshot、Command Runtime、Python Worker 混入 M07。

## 4. 后续预留

本轮不实现，但要保持接口不堵死后续:

- M10: 用当前 node/pin/schema/type 数据通道生成 cache fingerprint。
- M11: 用 Runtime event provenance 生成 RunSnapshot。
- M08/M09: 外部命令和 Python Worker 仍通过 Manifest/Schema/PinType/Adapter 接入。
- M12/M17/M18: UE5 Blueprint-like 执行流、控制节点、调试面板可以复用当前 ExecutionEvent 和 canonical payload 通道。

## 5. 验收命令

必须执行:

```powershell
cmake --build --preset gcc-release --target test_builtin_nodes
ctest --test-dir build/gcc-release -R "test_builtin_nodes|test_execution_plan_runtime" --output-on-failure --timeout 120
cmake --build --preset msvc-debug --config Debug --target test_builtin_nodes
ctest --test-dir build/msvc-debug -C Debug -R "test_builtin_nodes|test_execution_plan_runtime" --output-on-failure --timeout 120
```

建议执行:

```powershell
ctest --test-dir build/gcc-release --output-on-failure --timeout 300
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 300
```

覆盖率数字报告仍按上一轮标记: 如果本机没有 coverage target，不得宣称已经生成 95% 数字覆盖率。

## 6. 本轮执行结果

执行日期: 2026-06-19

已完成:

- 新增 `Constant -> ParameterMap -> UnitConvert -> DataSave` 最小联通 E2E。
- 新增 Runtime event provenance 断言，覆盖 `run_id`、`graph_id`、`plan_id`、`manifest_node_id`、`schema_id`、`type_id`。
- 新增 missing executor 负例，确认失败发生在 Runtime 且包含 `OO-RUNTIME-EXECUTOR-001`。
- 补齐 manifest/schema/pintype round-trip 和显式覆盖断言。
- 新增 builtin runtime schema 白名单守卫和非法 schema 负例，诊断码为 `OO-NODES-CONTRACT-005`。

验证结果:

```powershell
cmake --build --preset gcc-release --target test_builtin_nodes
ctest --test-dir build/gcc-release -R "test_builtin_nodes|test_execution_plan_runtime" --output-on-failure --timeout 120
cmake --build --preset msvc-debug --config Debug --target test_builtin_nodes
ctest --test-dir build/msvc-debug -C Debug -R "test_builtin_nodes|test_execution_plan_runtime" --output-on-failure --timeout 120
cmake --build --preset gcc-release
ctest --test-dir build/gcc-release --output-on-failure --timeout 300
cmake --build --preset msvc-debug --config Debug
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 300
```

结果: GCC Release 全量 39/39 通过；MSVC Debug 全量 39/39 通过。`test_thread_pool` 在两套配置下均通过，未复现超时。

未完成/不宣称:

- 本机未生成 coverage 数字报告，因此不宣称已经产出 95% 覆盖率报告。
- 未实现 M08/M09 外部命令与 Python Worker。
- 未实现 M10 cache fingerprint、M11 RunSnapshot、M12/M17/M18 UE5 Blueprint-like 调试 UI。
