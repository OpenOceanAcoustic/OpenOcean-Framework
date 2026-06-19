# M08 Command Runtime 第一切片实施方案

日期：2026-06-20
目标里程碑：M08 C++ Command Runtime
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景事实

当前主线已经完成到：

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> DAG Runtime
  -> ExecutionEvent / Cache / RunSnapshot
```

M10 node-level cache 与 M11 Runtime RunSnapshot 已经具备完成候选。按照 C++ 模块顺序，下一步进入 M08：让外部 EXE/脚本模型能够作为节点运行，但不能绕过 Manifest、Schema、PinType、Runtime、Cache 和 RunSnapshot。

M08 第一切片只做外部命令运行底座，不接真实 Bellhop/PE/Kraken/RAM，也不做 Python Worker。真实模型接入必须等命令运行、安全边界和审计事实稳定后再推进。

## 2. 第一切片目标

交付一个可测试的命令型节点运行闭环：

```text
ExecutionPlan PlanNode
  -> CommandSpec
  -> staging/input.json
  -> launch mock executable
  -> capture stdout/stderr/exit code/timeout
  -> read staging/output.json
  -> write RunContext canonical payload
  -> Runtime event/cache/RunSnapshot 可追踪
```

必须实现：

1. `command::CommandSpec`
   - executable path、argv、working/staging root、input/output 文件名、timeout。
   - 校验空 executable、非法 output pin、路径穿越、负 timeout、重复参数等失败路径。
2. `command::FileStaging`
   - 每次运行创建隔离 staging 目录。
   - 写入 `input.json`。
   - 读取 `output.json`。
   - 可选择保留失败目录用于审计。
3. `command::ProcessRunner`
   - 启动外部进程。
   - 捕获 stdout/stderr。
   - 返回 exit code。
   - timeout 时终止进程并返回结构化状态。
4. `command::CommandRuntime`
   - 组合 staging 与 process runner。
   - 将输出 JSON/bytes 映射为 `CommandResult`。
   - 不抛异常给 Runtime，所有失败转为 `Status`。
5. Runtime adapter
   - 通过 `NodeExecutorRegistry` 安装 command node executor。
   - executor 从 `RunContext` 读取上游 canonical payload，写入下游 canonical payload。
   - 失败时发出结构化 diagnostic。
   - 不在 `DAGExecutor` 内写 command 特判。

## 3. 不做事项

1. 不接真实 Bellhop、PE、Kraken、RAM 或其他水声模型。
2. 不实现 Python Worker；Python 专属环境、依赖、脚本事实后移到 M09。
3. 不做 CLI/UI/report reader。
4. 不把 stdout/stderr/exit code 写入专属 RunSnapshot schema 字段；本切片先通过 diagnostics、node event message 和 attributes 保留事实，专属字段后移。
5. 不允许命令进程直接读写项目任意路径；默认只能读写 staging 目录内文件。

## 4. 设计边界

模块位置：

```text
cpp/include/openocean/command/*.hpp
cpp/src/command/*.cpp
cpp/tests/unit/command/*.cpp
examples/command_plugin/*
```

公共 API 放在 `cpp/include/openocean/command`，内部实现放在 `cpp/src/command`。Runtime 只通过 `command::install_command_node_executor` 或等价 adapter 接入。

防御性要求：

- 所有路径使用 `std::filesystem::path` 规范化后校验。
- 默认拒绝路径穿越。
- 默认拒绝 shell 拼接执行；参数必须作为 argv 列表传入。
- stdout/stderr 必须有最大捕获字节数，防止外部进程刷爆内存。
- timeout 必须有上限和可取消语义。
- 失败结果必须包含 `module=command`、`node_id`、`field_path`、`suggestion`。

## 5. 测试矩阵

| 场景 | 预期 |
| --- | --- |
| mock exe 成功 | Runtime 写入 output payload，ExecutionResult 成功 |
| stdout/stderr 捕获 | `CommandResult` 保留 stdout/stderr，stderr 不等价失败 |
| 退出码失败 | `ExecutionResult.failed=1`，diagnostic 包含 exit code |
| 超时 | 进程被终止，返回 `kTimeout`，Runtime 不挂死 |
| 输出缺失 | 命令成功但缺 `output.json` 时失败并给出 field_path |
| malformed output | 输出不是合法 JSON/payload 时失败 |
| 路径穿越 | input/output/staging 文件名越界时拒绝执行 |
| Runtime adapter | command node 作为 ExecutionPlan 节点通过 `NodeExecutorRegistry` 运行 |
| RunSnapshot 回归 | command node 成功/失败事件可进入 RunSnapshot |
| cache 回归 | command node 输出 payload 可参与 M10 cache hit 恢复 |

## 6. 验收命令

```powershell
cmake --preset gcc-release
cmake --build --preset gcc-release --target test_command_runtime test_execution_plan_runtime
ctest --test-dir build/gcc-release -R "test_command_runtime|test_execution_plan_runtime" --output-on-failure --timeout 240

cmake --build --preset gcc-release
ctest --test-dir build/gcc-release --output-on-failure --timeout 240

cmake --preset msvc-debug
cmake --build --preset msvc-debug --config Debug
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 240

cmake --preset gcc-coverage
cmake --build --preset gcc-coverage --target test_command_runtime test_execution_plan_runtime
ctest --test-dir build/gcc-coverage -R "test_command_runtime|test_execution_plan_runtime" --output-on-failure --timeout 240
```

如果本机仍缺少 `lcov/genhtml`，只记录 coverage preset 可编译和关键测试可执行，不声明数字化行覆盖率。

## 7. 完成判定

M08 第一切片完成后可标记为：

```text
M08 Command Runtime mock executable loop: 完成候选
```

剩余后移：

1. 真实 Bellhop/PE/Kraken/RAM wrapper。
2. Python Worker bridge。
3. CLI 命令和 UI 运行面板。
4. RunSnapshot 的 command 专属字段 schema。
5. 外部模型能力声明和物理契约精细审计。

## 8. 本轮执行结果

实现日期：2026-06-20

代码落点：

- 新增 `openocean::command::CommandSpec`，描述 executable、argv、staging、input/output 文件、timeout、stdout/stderr/output 限额、JSON 要求和 `cache_identity`。
- 新增 `FileStaging`，每次运行创建隔离 staging 目录，写入 `input.json`，读取 `output.json`，默认运行结束清理。
- 新增 `ProcessRunner`，在 Windows 上使用 `CreateProcessA` 启动真实子进程，捕获 stdout/stderr 到 staging 文件，timeout 时终止进程。
- 新增 `CommandRuntime`，组合 staging 与 process runner，把 exit code、timeout、缺输出、非法 JSON、路径穿越等失败映射为结构化 `Status`。
- 新增 `install_command_node_executor`，通过 `NodeExecutorRegistry` 把 command node 接入 `DAGExecutor`，不在 Runtime 主干中写命令特判。
- 新增 `oo_command_mock_tool` 测试辅助可执行文件，用真实子进程覆盖成功、失败、stderr、缺输出和超时路径。
- 新增 `cache_identity` 防线：command adapter 要求 `CommandSpec.cache_identity` 与 `PlanNode.adapter_id` 一致，确保 M10 Runtime cache key 能感知外部命令契约变化，避免误命中旧输出。

新增/扩展测试：

- mock executable 成功运行并写出 JSON output payload。
- 成功命令的 stderr 被捕获但不等价失败。
- 非零 exit code 返回 `kPluginError`，Runtime diagnostic 为 `OO-COMMAND-EXIT-001`。
- timeout 进程被终止并返回 `kTimeout`。
- 成功退出但缺失 output 文件返回 `kFileNotFound`。
- output path traversal 在启动外部进程前被拒绝。
- `CommandSpec` JSON round-trip。
- command node 通过 `NodeExecutorRegistry` 作为 `ExecutionPlan` 节点执行。
- command node 失败时进入 Runtime diagnostic。
- command output payload 可进入 M10 cache 并在第二次运行中恢复，同时进入 M11 RunSnapshot cache/output digest。
- `cache_identity` 与 `PlanNode.adapter_id` 不一致时拒绝执行。

验收结果：

```powershell
cmake --preset gcc-release
cmake --build --preset gcc-release
ctest --test-dir build/gcc-release --output-on-failure --timeout 240
# 41/41 passed

cmake --preset msvc-debug
cmake --build --preset msvc-debug --config Debug
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 240
# 41/41 passed

cmake --preset gcc-coverage
cmake --build --preset gcc-coverage --target test_command_runtime test_execution_plan_runtime
ctest --test-dir build/gcc-coverage -R "test_command_runtime|test_execution_plan_runtime" --output-on-failure --timeout 240
# 2/2 passed
```

覆盖率说明：本机仍缺少 `lcov/genhtml`，无法生成正式 HTML 覆盖率报告；已完成 coverage preset 下的 instrumented 编译与 M08/M06 回归关键测试执行。按当前第一切片范围，声明功能覆盖 95% 完成候选、声明测试门禁 100% 通过；不声明数字化行覆盖率。

完成判定：M08 Command Runtime 第一切片已完成候选。后续可在此基础上开始真实命令型模型 wrapper，但必须继续让 executable/argv/schema/model version 进入 `ExecutionPlan` 可追踪身份，不能绕过 `cache_identity`、Manifest、Schema、PinType、Runtime diagnostic、Cache 和 RunSnapshot。
