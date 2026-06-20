# M09 Python Pipe Contract 收口方案

日期：2026-06-20
目标里程碑：M09 Python Worker Bridge
切片编号：M09.2
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景判断

M09.1 已经实现进程隔离 Python worker，实际数据通道是 stdin/stdout 管道，命令行只用于启动 `python worker.py args...`。但当前公共契约名称仍主要围绕 `PythonWorkerSpec`、`PythonWorkerRequest`、`PythonWorkerResponse`，容易让后续实现者误解为“命令行参数通信”。

本收口切片把该约定正式命名为 **Python Pipe Contract**：

```text
argv      -> process launch only
stdin     -> request pipe
stdout    -> response pipe
stderr    -> diagnostic log pipe only
artifact  -> large data plane
```

该契约继续保持 Python 不嵌入 C++ 主进程，避免 pybind11 嵌入式桥破坏隔离边界。pybind11 仍可作为 worker 内部算法加速方式。

## 2. 目标

新增显式 `PythonPipeContract`，把以下内容从“实现细节”提升为“可审计契约”：

- transport：`stdio_pipe`
- request stream：`stdin`
- response stream：`stdout`
- error stream：`stderr`
- framing：`ndjson_line`
- encoding：`utf8_json`
- protocol：`openocean.python_worker.v1`
- stderr policy：`diagnostic_log_only`
- message limit：`max_message_bytes`

## 3. 不改变的边界

- 不把 payload 放进命令行参数。
- 不把 stderr 当作成功数据通道。
- 不做长期 worker pool。
- 不做共享内存数据面。
- 不拍定水声专属物理数据字段。

## 4. 实施清单

| 编号 | 工作项 | 验收 |
| --- | --- | --- |
| P01 | 新增 `PythonPipeContract` 结构 | 公开头文件可见，默认值表达 stdio pipe 契约 |
| P02 | 新增 pipe contract 校验 | transport/framing/encoding/stream/stderr policy/protocol/limit 均可拒绝非法值 |
| P03 | `PythonWorkerSpec` 携带 pipe contract | JSON round-trip 不丢失 pipe 契约 |
| P04 | `PythonProcess` 使用有效 pipe contract | message size、framing、stdio 语义来自显式契约 |
| P05 | 测试覆盖 | 新增 round-trip 与非法 pipe 契约负例 |
| P06 | 示例更新 | spec template 中显式出现 `pipe_contract` |
| P07 | 文档回写 | 记录完成项、测试命令、未完成项 |

## 5. 防御性约束

- 若 `transport != stdio_pipe`，本切片必须拒绝，而不是降级猜测。
- 若 `framing != ndjson_line`，必须拒绝。
- 若 `encoding != utf8_json`，必须拒绝。
- 若 request/response/error stream 不分别为 `stdin/stdout/stderr`，必须拒绝。
- `stderr` 只允许作为诊断日志，不能成为数据输出。
- `max_message_bytes` 必须大于 0，并用于请求与响应大小上限。

## 6. 验收命令

```powershell
D:\cmake\bin\cmake.EXE --build build/gcc-debug --target test_python_worker -j 8
ctest --test-dir build/gcc-debug -R test_python_worker --output-on-failure --timeout 240

D:\cmake\bin\cmake.EXE --build build/gcc-debug -j 8
ctest --test-dir build/gcc-debug --output-on-failure --timeout 240

D:\cmake\bin\cmake.EXE --build build/gcc-release -j 8
ctest --test-dir build/gcc-release --output-on-failure --timeout 240

D:\cmake\bin\cmake.EXE --build build/msvc-debug --config Debug --parallel 8
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 240
```

## 7. 完成判定

本切片完成后，M09 的交互模型应表述为：

```text
PythonWorkerSpec
  -> PythonPipeContract
  -> PythonWorkerRequest over stdin pipe
  -> PythonWorkerResponse over stdout pipe
  -> stderr diagnostic log
  -> artifact data plane for large payloads
```

如果未来要扩展 worker pool、socket、named pipe 或 shared memory，必须新增 contract version 或 transport adapter，不能复用 `stdio_pipe` 的语义偷偷改变行为。

## 8. 实施结果回写

实施时间：2026-06-20
实现提交范围：工作区待提交

### 8.1 已完成

- 新增 `python::PythonPipeContract`，公开默认 stdio pipe 契约。
- 新增 `validate_python_pipe_contract`，拒绝非 `stdio_pipe`、非 `ndjson_line`、非 `utf8_json`、错误 stream、错误 stderr policy、错误 protocol 与非法 message limit。
- `PythonWorkerSpec` 已携带 `pipe_contract`。
- `PythonWorkerSpec` JSON round-trip 已输出并读取 `pipe_contract`。
- `PythonProcess` 使用有效 pipe contract 的 `max_message_bytes` 作为请求与响应上限。
- 示例 `examples/python_worker/python_worker_spec.template.json` 已显式包含 `pipe_contract`。
- 单元测试新增：
  - `PythonPipeContract: round trips explicit stdio pipe contract`
  - `PythonPipeContract: rejects unsupported transport`
  - `PythonWorkerSpec: rejects invalid nested pipe protocol`

### 8.2 验证结果

已通过：

```powershell
D:\cmake\bin\cmake.EXE --build build/gcc-debug --target test_python_worker -j 8
ctest --test-dir build/gcc-debug -R test_python_worker --output-on-failure --timeout 240 -V
# All tests passed (86 assertions in 18 test cases)

D:\cmake\bin\cmake.EXE --build build/gcc-debug -j 8
ctest --test-dir build/gcc-debug --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 42

D:\cmake\bin\cmake.EXE --build build/gcc-release -j 8
ctest --test-dir build/gcc-release --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 42

D:\cmake\bin\cmake.EXE --build build/msvc-debug --config Debug --parallel 8
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 42

D:\cmake\bin\cmake.EXE --build build/gcc-coverage --target test_python_worker -j 8
ctest --test-dir build/gcc-coverage -R test_python_worker --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 1
```

覆盖率说明：本机仍缺 `lcov/genhtml`，因此不宣称已生成数字化行覆盖率 HTML 报告。

### 8.3 收口结论

M09 当前交互边界已明确为：

```text
command line argv = process launch only
stdin pipe        = request envelope
stdout pipe       = response envelope
stderr pipe       = diagnostic log only
artifact path     = large data plane
```

这满足“进程应通过管道契约传递”的架构主线，避免后续把命令行参数误用为数据协议。
