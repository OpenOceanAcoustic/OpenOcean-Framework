# M09 Python Worker 第一切片实施方案

日期：2026-06-20
目标里程碑：M09 Python Worker Bridge
切片编号：M09.1
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 文档事实依据

M09 工作包要求：

- Python 不嵌入 C++ 主进程。
- 每个 Python 插件声明环境。
- 通信协议必须版本化。
- 大数组不能强制 JSON 化。
- Python dict、kwargs 只能作为 adapter 内部实现，不得替代 Source / Environment / PropagationProduct / Receiver / Signal / Result 主契约。
- Worker 错误必须映射为结构化 Diagnostic，并保留 node、pin、field_path 或 adapter_id。

M08 已完成 Command Runtime 的蓝图节点运行闭环，M10/M11 已完成 Runtime cache 和 RunSnapshot 完成候选。因此 M09 可以直接沿用：

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> DAG Runtime
  -> PythonWorkerBridge
  -> isolated Python worker process
  -> RunContext / Diagnostic / Cache / RunSnapshot
```

## 2. 本切片目标

M09.1 只做“进程隔离 Python Worker 最小闭环”，不做完整 Python 包管理平台。

目标闭环：

```text
PythonWorkerSpec
  -> PythonWorkerMessage
  -> PythonProcess
  -> PythonWorkerBridge
  -> mock Python worker
  -> Runtime adapter
  -> RunContext payload / Diagnostic
```

## 3. 通信原则

默认方案：

```text
管道契约：stdio_pipe
控制面：stdin/stdout NDJSON，一行一个版本化 JSON envelope
诊断面：stderr diagnostic log only
数据面：artifact reference，小 payload 可 inline，大 payload 走文件引用
```

不采用 pybind11 作为 C++ Runtime 与 Python Worker 的默认通信方式。原因是 pybind11 常见用法会让主进程嵌入 Python 或加载 Python 扩展，破坏 M09 的隔离目标。

pybind11 允许作为 Python worker 内部的算法加速方式：

```text
C++ Runtime
  -> isolated Python worker process
  -> Python code imports optional pybind11 extension
```

Python 内部可以使用 `dict`、`dataclass`、`pydantic model` 或 numpy 对象；但跨进程边界必须落到版本化 envelope，并携带 Schema / PinType / contract_version / pin_id / adapter_id。

## 4. 协议草案

请求：

```json
{
  "protocol": "openocean.python_worker.v1",
  "kind": "run",
  "request_id": "run-001",
  "node_id": "python_node",
  "manifest_node_id": "Python.External",
  "adapter_id": "mock-python-v1",
  "inputs": {
    "input": {
      "schema_id": "PythonJson",
      "type_id": "python.json",
      "contract_version": 1,
      "encoding": "json",
      "payload": {
        "range_m": 1200
      }
    }
  }
}
```

响应：

```json
{
  "protocol": "openocean.python_worker.v1",
  "kind": "result",
  "request_id": "run-001",
  "ok": true,
  "outputs": {
    "output": {
      "schema_id": "PythonJson",
      "type_id": "python.json",
      "contract_version": 1,
      "encoding": "json",
      "payload": {
        "ok": true
      }
    }
  },
  "diagnostics": []
}
```

大数组引用：

```json
{
  "schema_id": "PressureField",
  "type_id": "acoustics.pressure_field",
  "contract_version": 1,
  "encoding": "npy_file",
  "path": "staging/input_pressure.npy",
  "dtype": "float64",
  "shape": [128, 256],
  "sha256": "..."
}
```

M09.1 必须实现 `json` inline 与 `file_ref` / `npy_file` 元数据校验；不要求实现高性能共享内存。

## 5. 计划文件拆分

实现仓库建议新增：

- `cpp/include/openocean/python/python_worker.hpp`
- `cpp/include/openocean/python/python_worker_protocol.hpp`
- `cpp/src/python/python_worker.cpp`
- `cpp/src/python/python_worker_protocol.cpp`
- `cpp/tests/helpers/python_mock_worker.py`
- `cpp/tests/unit/python/test_python_worker.cpp`
- `examples/python_worker/README.md`
- `examples/python_worker/python_worker_spec.template.json`
- `examples/python_worker/python_blueprint_workflow.json`

CMake：

- 新增 `test_python_worker`。
- 测试目标需要能定位 `python_mock_worker.py`。
- 若未发现可用 Python 解释器，M09 测试必须给出清晰 skip 或 configure diagnostic，不允许静默假通过。

## 6. 公共 API 草案

建议类：

- `python::PythonWorkerSpec`
  - Python executable path
  - worker script path
  - arguments
  - staging_root
  - protocol_version
  - adapter_id / cache_identity
  - timeout
  - max_stdout_bytes / max_stderr_bytes / max_message_bytes
  - environment map
  - allowed_artifact_roots
- `python::PythonWorkerMessage`
  - request / response envelope
  - input / output pin payload contract
  - artifact reference metadata
  - JSON round-trip
- `python::PythonProcess`
  - spawn isolated process
  - write NDJSON request
  - read one response line
  - timeout kill
  - stdout/stderr capture
- `python::PythonWorkerBridge`
  - validate spec
  - map ExecutionPlan node to worker request
  - restore outputs into RunContext
  - emit Diagnostic on failure
- `python::install_python_worker_node_executor`
  - install Runtime adapter into `NodeExecutorRegistry`

## 7. 本切片不做事项

1. 不做完整 conda/venv 自动创建。
2. 不做长期 worker pool。
3. 不做共享内存高性能数组通道。
4. 不做 pybind11 嵌入式主进程桥。
5. 不做真实 AI / 反演 / 信号处理算法。
6. 不拍定水声专属物理数据字段。
7. 不做 UI、CLI、报告页面。

## 8. 功能覆盖矩阵

M09.1 功能覆盖率目标：95%。以下矩阵共 20 项，完成候选至少覆盖 19 项；P0 项必须全部完成。

| 编号 | 功能点 | 等级 | 验收 |
| --- | --- | --- | --- |
| F01 | `PythonWorkerSpec` JSON round-trip | P0 | 保存再读取不丢语义 |
| F02 | spec 必填字段校验 | P0 | 缺 executable / script / adapter_id 有结构化错误 |
| F03 | protocol 常量与版本校验 | P0 | 非 `openocean.python_worker.v1` 被拒绝 |
| F04 | request envelope 构造 | P0 | node/pin/schema/type/version 完整 |
| F05 | response envelope 解析 | P0 | ok/result/diagnostics 可解析 |
| F06 | inline JSON payload | P0 | 小 payload 可往返 |
| F07 | artifact reference metadata | P0 | path/dtype/shape/hash 字段可校验 |
| F08 | path traversal 防护 | P0 | artifact path 不得逃逸 staging/allowed roots |
| F09 | isolated process launch | P0 | mock worker 可启动 |
| F10 | stdin/stdout NDJSON request/response | P0 | 一次请求一次响应闭环 |
| F11 | worker timeout kill | P0 | 超时返回 `kTimeout` / diagnostic |
| F12 | worker crash 映射 | P0 | 非零退出或断流有 diagnostic |
| F13 | malformed response 拒绝 | P0 | JSON 错误或缺字段有 field_path |
| F14 | oversized message 防护 | P0 | 超过 max_message_bytes 被拒绝 |
| F15 | stderr capture | P1 | worker warning 可审计但不污染成功结果 |
| F16 | Runtime adapter 安装 | P0 | `Python.External` 可注册 executor |
| F17 | Blueprint smoke | P0 | GraphCompiler -> Runtime -> mock Python worker |
| F18 | cache identity / adapter_id 检查 | P0 | node.adapter_id 必须匹配 spec |
| F19 | RunContext output restore | P0 | 输出进入 canonical data store |
| F20 | 示例目录 | P1 | spec、workflow、README 可读 |

## 9. 测试矩阵

测试完成度目标：100%。含义是声明门禁内测试全部通过，不等同于声称所有未来行为都已被测试。

必须新增或覆盖：

| 测试 | 覆盖 |
| --- | --- |
| `PythonWorkerSpec: round trips through JSON` | F01 |
| `PythonWorkerSpec: rejects missing required fields` | F02 |
| `PythonWorkerProtocol: rejects unsupported protocol version` | F03 |
| `PythonWorkerProtocol: round trips request and response envelopes` | F04/F05 |
| `PythonWorkerProtocol: validates artifact references and path roots` | F07/F08 |
| `PythonProcess: runs mock worker and reads one NDJSON response` | F09/F10 |
| `PythonProcess: terminates timed out worker` | F11 |
| `PythonProcess: reports crashed worker with stderr` | F12/F15 |
| `PythonWorkerBridge: rejects malformed worker response` | F13 |
| `PythonWorkerBridge: rejects oversized response` | F14 |
| `PythonWorkerBridge: installs Runtime executor and writes RunContext output` | F16/F19 |
| `PythonWorker smoke: compiles and runs Blueprint Python.External node` | F17/F18 |

## 10. 防御性编程要求

- 所有 public spec/message 入口必须先校验 required 字段、版本、大小、路径和 NUL byte。
- 不允许裸 `dict`、kwargs 或 UI 私有状态跨过 Runtime 边界。
- 所有失败必须返回 `Status` / `Result` 或 Runtime Diagnostic，不允许吞异常。
- worker 进程句柄、管道、临时目录必须 RAII 清理。
- 超时必须杀掉 worker 进程，不能只让调用方等待失败。
- stderr/stdout 捕获必须有大小上限。
- artifact path 必须限制在 staging root 或 allowed roots 下。
- 成功路径也必须校验输出 pin 是否在 ExecutionPlan 中声明。

## 11. 验收命令

```powershell
cmake --build --preset gcc-release --target test_python_worker
ctest --test-dir build\gcc-release -R test_python_worker --output-on-failure --timeout 240

cmake --build --preset gcc-release
ctest --test-dir build\gcc-release --output-on-failure --timeout 240

cmake --build --preset msvc-debug
ctest --test-dir build\msvc-debug -C Debug --output-on-failure --timeout 240

cmake --preset gcc-coverage
cmake --build --preset gcc-coverage --target test_python_worker
ctest --test-dir build\gcc-coverage -R test_python_worker --output-on-failure --timeout 240
```

覆盖率说明：

- 功能覆盖率 95% 必须由第 8 节矩阵证明。
- 测试 100% 必须由第 9 节声明门禁全绿证明。
- 数字化行覆盖率必须依赖真实 coverage artifact；本机若仍缺 `lcov/genhtml`，只能记录 coverage preset 构建与测试通过，不能伪造行覆盖率百分比。

## 12. 完成判定

M09.1 完成候选必须满足：

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> PythonWorkerBridge
  -> isolated mock Python worker
  -> RunContext output / Diagnostic
```

并且：

- 功能矩阵至少 19/20，P0 全部完成。
- 声明测试 100% 通过。
- GCC Release 与 MSVC Debug 全量测试通过。
- coverage preset 下 `test_python_worker` 可构建可执行。
- 未完成项明确后移，不得用 happy path 冒充完成。

## 13. 实施结果回写

实施时间：2026-06-20
实现提交范围：工作区待提交

### 13.1 已实现内容

- 新增 `openocean/python/python_worker.hpp` 与 `src/python/python_worker.cpp`。
- 新增显式 `PythonPipeContract`，将 stdin/stdout/stderr、NDJSON framing、UTF-8 JSON encoding 与 stderr policy 固化为可审计契约。
- 实现 `PythonWorkerSpec` JSON round-trip、required 字段、NUL byte、timeout、byte limit、协议版本校验。
- 实现 `PythonDataRef` inline JSON 与 `file_ref` / `npy_file` 元数据校验，包含 path traversal 与 allowed root 防护。
- 实现 `PythonWorkerRequest` / `PythonWorkerResponse` NDJSON envelope 编解码。
- 实现 `PythonProcess`：
  - 进程隔离启动 Python worker。
  - stdin 写入一行 request。
  - stdout 读取一行 response。
  - stderr 捕获。
  - stdout/stderr 上限与截断标记。
  - 超时 kill。
  - 非零退出映射 `kPluginError`。
- 实现 `install_python_worker_node_executor`：
  - 注册 `Python.External` Runtime executor。
  - `PlanNode::adapter_id` 与 `PythonWorkerSpec::cache_identity` 强校验。
  - 上游 `RunContext` canonical input 读取。
  - worker output pin/schema/type/version 与 `ExecutionPlan` 输出契约强校验。
  - 输出写回 `RunContext::put_data`。
  - Runtime Diagnostic 结构化映射。
- 新增 mock worker：`cpp/tests/helpers/python_mock_worker.py`。
- 新增示例目录：`examples/python_worker/`。
- CMake 自动发现 Python3 interpreter，并将解释器路径与 mock worker 路径注入 `test_python_worker`；未发现解释器时测试显式 skip。

### 13.2 功能覆盖矩阵状态

| 编号 | 状态 | 证据 |
| --- | --- | --- |
| F01 | 完成 | `PythonWorkerSpec: round trips through JSON and validates decoded spec` |
| F02 | 完成 | `PythonWorkerSpec: rejects missing required fields` |
| F03 | 完成 | `PythonWorkerProtocol: rejects unsupported protocol version` |
| F04 | 完成 | request envelope round-trip 与 Runtime request 构造 |
| F05 | 完成 | response envelope round-trip 与 worker response parse |
| F06 | 完成 | inline JSON payload round-trip |
| F07 | 完成 | artifact metadata 校验 |
| F08 | 完成 | path traversal 防护 |
| F09 | 完成 | mock worker process launch |
| F10 | 完成 | stdin/stdout NDJSON request/response |
| F11 | 完成 | timeout kill |
| F12 | 完成 | crash/stderr 映射 |
| F13 | 完成 | malformed response 拒绝 |
| F14 | 完成 | oversized response 拒绝 |
| F15 | 完成 | stderr success capture |
| F16 | 完成 | Runtime executor 注册 |
| F17 | 完成 | Blueprint -> GraphCompiler -> Runtime -> Python worker smoke |
| F18 | 完成 | cache identity / adapter_id mismatch 拒绝 |
| F19 | 完成 | output 写回 canonical RunContext |
| F20 | 完成 | example spec/workflow/README |

结论：20/20 完成，P0 全部完成，满足本切片 95% 功能覆盖率门槛。

### 13.3 测试结果

已通过：

```powershell
D:\cmake\bin\cmake.EXE --preset gcc-debug
D:\cmake\bin\cmake.EXE --build build/gcc-debug --target test_python_worker -j 8
ctest --test-dir build/gcc-debug -R test_python_worker --output-on-failure -V
# All tests passed (86 assertions in 18 test cases)

D:\cmake\bin\cmake.EXE --build build/gcc-debug -j 8
ctest --test-dir build/gcc-debug --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 42

D:\cmake\bin\cmake.EXE --preset gcc-release
D:\cmake\bin\cmake.EXE --build build/gcc-release -j 8
ctest --test-dir build/gcc-release --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 42

D:\cmake\bin\cmake.EXE --preset msvc-debug
D:\cmake\bin\cmake.EXE --build build/msvc-debug --config Debug --parallel 8
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 42

D:\cmake\bin\cmake.EXE --preset gcc-coverage
D:\cmake\bin\cmake.EXE --build build/gcc-coverage --target test_python_worker -j 8
ctest --test-dir build/gcc-coverage -R test_python_worker --output-on-failure --timeout 240 -V
# All tests passed (86 assertions in 18 test cases)
```

测试完成度结论：声明门禁 100% 通过。

覆盖率说明：本机 `gcc-coverage` 配置提示 `lcov/genhtml 未安装 — 覆盖率报告不可用`，因此本次只证明 coverage preset 下 M09 测试可构建并通过，不宣称已生成 95% 数字化行覆盖率报告。

### 13.4 后移事项

- 不做长期 Python worker pool。
- 不做 venv/conda 自动创建。
- 不做共享内存大数组通道。
- 不做 pybind11 主进程嵌入桥。
- 不拍定水声专属物理数据字段；等算法物理契约冻结后再做精细审计。
