# M08 Command Runtime 验收收口方案

日期：2026-06-20
目标里程碑：M08 C++ Command Runtime
切片编号：M08.2
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景事实

M08 第一切片已经完成 mock EXE 命令运行闭环：

```text
CommandSpec
  -> FileStaging
  -> ProcessRunner
  -> CommandRuntime
  -> NodeExecutorRegistry adapter
  -> Cache / RunSnapshot regression
```

但 M08 工作包的验收标准是“读取 JSON 的用户 EXE 可以作为蓝图节点运行”。严格验收不能只手写 `ExecutionPlan::PlanNode`，必须证明：

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> CommandRuntime
  -> mock user executable
  -> RunContext payload / Cache / RunSnapshot
```

## 2. 本切片目标

M08.2 只做验收收口，不接真实 Bellhop/PE/Kraken/RAM，不做 Python Worker，也不引入 YAML/TS 节点格式。

必须完成：

1. Command 公共契约
   - `command_plugin_manifest()`
   - `command_schemas()`
   - `command_pin_types()`
   - `command_type_registry()`
   - 常量化 `openocean.command`、`Command.External`、`CommandJson`、`CommandSpec`、`command.json`、`input`、`output`
2. Blueprint E2E smoke
   - 构造 Blueprint Graph command node
   - 使用 `GraphCompiler(command_type_registry())` 编译
   - 验证 `PlanNode.adapter_id == CommandSpec.cache_identity`
   - Runtime 通过 `install_command_node_executor` 执行 mock user executable
   - 输出进入 `RunContext` canonical payload
3. 防御性负例
   - executable 不存在
   - input payload 非法 JSON
   - output payload 非法 JSON
   - stdout/stderr 截断标记
   - staging 失败保留策略
4. 示例目录
   - `examples/command_runtime/README.md`
   - `examples/command_runtime/command_spec.template.json`
   - `examples/command_runtime/input.json`
   - `examples/command_runtime/command_blueprint_workflow.json`

## 3. 不做事项

1. 不实现真实外部声场模型 wrapper。
2. 不做 command 专属 RunSnapshot schema 字段。
3. 不做 CLI 命令和 UI 面板。
4. 不改 Runtime 主干，不在 `DAGExecutor` 中加入 command 分支。
5. 不把 YAML/TS 纳入核心契约。

## 4. 验收矩阵

| 场景 | 验收 |
| --- | --- |
| Command Manifest | `PluginManifestValidator` 通过，JSON round-trip 保语义 |
| Command Schema | `CommandJson` / `CommandSpec` schema round-trip 保语义 |
| Command PinType | `command.json` 可注册，input/output 同类型连接通过 |
| Blueprint E2E smoke | 从 GraphCompiler 到 Runtime 真实执行 mock EXE |
| executable missing | 返回 command diagnostic，不启动 Runtime 伪成功 |
| invalid input JSON | CommandRuntime 拒绝执行 |
| malformed output JSON | CommandRuntime 返回 `kJsonSyntax` |
| stdout/stderr truncation | 超限时设置 truncated 标记，结果仍可审计 |
| staging retention | failure/success 保留策略可测 |
| Cache/RunSnapshot 回归 | 命令节点输出仍可 cache hit 并进入 RunSnapshot |

## 5. 实施结果

已完成：

1. `cpp/include/openocean/command/command_runtime.hpp`
   - 新增 Command Runtime 公共 ID 常量。
   - 新增 Manifest、Schema、PinType、TypeRegistry 导出函数。
2. `cpp/src/command/command_runtime.cpp`
   - 新增 `openocean.command` 插件清单。
   - 新增 `Command.External` 节点清单，角色为 `Control`。
   - 新增 `CommandJson` / `CommandSpec` schema。
   - 新增 `command.json` PinType 与 registry 构造。
3. `cpp/tests/helpers/command_mock_tool.cpp`
   - 新增 malformed output 模式。
   - 新增 oversized stdout/stderr 模式。
4. `cpp/tests/unit/command/test_command_runtime.cpp`
   - 新增公共契约测试。
   - 新增 Blueprint Graph -> GraphCompiler -> DAGExecutor -> CommandRuntime E2E smoke。
   - 新增 missing executable、invalid input JSON、malformed output JSON、stdout/stderr truncation、staging retention 防御性负例。
5. `examples/command_runtime/`
   - 新增命令节点示例说明、CommandSpec 模板、输入 payload、蓝图 workflow。

设计判断：

`Command.External` 当前登记为 `Control`，不是 `Processing`。原因是 Command Runtime 是外部命令适配器，不代表具体声学算法能力；在真实 Bellhop/PE/Kraken/RAM wrapper 拍定前，不能提前冒充 DOA、matched-field 或 propagation 物理能力。现有 `GraphCompiler` 对 `Control` 节点允许桥接连接，符合 UE5 Blueprint 式“节点先成图、执行由适配器承接”的主线。

## 6. 验证命令与结果

已执行：

```powershell
cmake --build --preset gcc-release --target test_command_runtime
ctest --test-dir build\gcc-release -R test_command_runtime --output-on-failure --timeout 240
```

结果：通过，`test_command_runtime` 1/1。

```powershell
cmake --build --preset gcc-release
ctest --test-dir build\gcc-release --output-on-failure --timeout 240
```

结果：通过，GCC Release 全量 41/41。

```powershell
cmake --build --preset msvc-debug
ctest --test-dir build\msvc-debug -C Debug --output-on-failure --timeout 240
```

结果：通过，MSVC Debug 全量 41/41。

```powershell
cmake --preset gcc-coverage
cmake --build --preset gcc-coverage --target test_command_runtime
ctest --test-dir build\gcc-coverage -R test_command_runtime --output-on-failure --timeout 240
```

结果：通过，coverage preset 下 `test_command_runtime` 1/1。

说明：本机仍缺 `lcov/genhtml`，因此只确认 coverage preset 插桩构建和测试通过，不声明数字化行覆盖率报告。

## 7. 完成判定

M08.2 Command Runtime 验收收口可标记为“完成候选”：

```text
Blueprint Graph -> GraphCompiler -> ExecutionPlan -> CommandRuntime -> mock EXE -> RunContext
```

仍然后移：

1. Bellhop/PE/Kraken/RAM 真实 wrapper。
2. M09 Python Worker。
3. M15 CLI / M16 Report / M18 UI。
4. command 专属 RunSnapshot 字段。
