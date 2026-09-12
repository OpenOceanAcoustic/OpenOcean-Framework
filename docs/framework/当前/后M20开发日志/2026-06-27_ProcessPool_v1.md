# 2026-06-27 ProcessPool v1

## Status

已提交并推送。

- Code commit: `f3fbf4f Process feat: add safe local process pool`
- Docs commit: `6c5efbd docs: record process pool infrastructure`

## Summary

ProcessPool v1 是 M08/M09 进程型插件运行时基础设施补丁，不是 M21，也不是水声算法模块。它的目的不是替代进程隔离，而是在安全进程边界内减少高频 worker 的启动成本。

## Code Facts

涉及模块：

- `cpp/include/openocean/process/process_pool.hpp`
- `cpp/src/process/process_pool.cpp`
- `cpp/tests/helpers/process_pool_mock_worker.cpp`
- `cpp/tests/unit/process/test_process_pool.cpp`

核心类型：

- `ProcessWorkerSpec`
- `ProcessPoolKey`
- `ProcessPoolPolicy`
- `ProcessPoolManager`
- `WorkerLease`

协议：

```text
openocean.process_worker.v1
NDJSON over stdio
init / run / reset / health / shutdown
```

## Design Boundary

- Pooling 是 opt-in。
- worker 内部串行处理请求，并发通过多个 worker 实现。
- 不做 DLL unload。
- 不做运行中替换 executable。
- 不池化任意 command。
- 不替代 Python one-shot 安全边界。

## Acceptance

ProcessPool v1 覆盖：

- key 稳定性与 generation/cache identity 变化。
- acquire lease 启动 worker，run 返回 smoke 结果。
- 健康 worker 可复用。
- 超过 max workers 时 lease 等待并可超时失败。
- run timeout、request id mismatch、bad JSON、输出超限、reset/health failure 均销毁 worker。
- shutdown 清理 worker 和工作目录。

## Follow-ups

- 只允许显式协议 worker 使用池化路径。
- 与 DAG Runtime 的产品级接入由 ProtocolWorkerRuntime 切片承担。
