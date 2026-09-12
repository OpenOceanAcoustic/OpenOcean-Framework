# Current fact

Code committed as `bec79dd`, docs committed as `512e6bf`; not pushed yet. Historical status text below is kept for traceability.

# 2026-06-27 ProtocolWorkerRuntime Integration

## Status

已实现并测试，待提交。

当前代码仓库工作区包含未提交变更：

- `cpp/include/openocean/process/protocol_worker_runtime.hpp`
- `cpp/src/process/protocol_worker_runtime.cpp`
- `cpp/tests/unit/process/test_protocol_worker_runtime.cpp`
- `cpp/CMakeLists.txt`

## Summary

本切片把 ProcessPool v1 接入生产形态的 Runtime 路径，但不池化任意命令行工具。新增 `ProtocolWorkerRuntime` facade，只允许显式实现 `openocean.process_worker.v1` 的 worker 通过 `NodeExecutorRegistry` 进入 DAG Runtime。

## Runtime Path

```text
Runner
  -> DAG Runtime
  -> NodeExecutorRegistry
  -> ProtocolWorkerRuntime
  -> ProcessPoolManager
  -> openocean.process_worker.v1 worker
  -> RunSnapshot / cache / diagnostics
```

## Code Facts

新增 API：

- `process::ProtocolWorkerRuntime`
- `process::ProtocolWorkerRuntimeSpec`
- `process::ProtocolWorkerRuntimeOptions`
- `process::protocol_worker_effective_cache_identity`
- `process::install_protocol_worker_node_executor`

关键语义：

- `PlanNode::adapter_id` 必须等于 protocol worker effective cache identity。
- effective identity 包含 plugin id/version、ABI、manifest node、cache identity、executable digest、protocol version、environment fingerprint、M19 generation。
- RunSnapshot 节点 attributes 写入 pool key、generation、worker id、pid、reused、executable digest、environment fingerprint。

## Design Boundary

- 普通 `CommandRuntime` 仍默认 one-shot。
- 当前 `PythonWorker` 仍保持管道进程边界，不默认池化。
- 不新增第二条产品执行路径。
- 不定义水声物理 payload。

## Acceptance Executed

已执行并通过：

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "protocol_worker|process_pool" --output-on-failure
ctest --preset gcc-debug --output-on-failure
git diff --check
```

最近一次全量测试结果：57/57 通过。

## Follow-ups

- 提交本切片代码和文档。
- 后续再决定是否让 Python worker 或 command persistent worker 显式适配 `openocean.process_worker.v1`。
- 不应把非协议 worker 自动放进进程池。
