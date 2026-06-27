# Framework Canonical Design

Date: 2026-06-27

OpenOcean 当前主线是通用 UE5 Blueprint-like 仿真框架。它提供可保存、可编译、可运行、可缓存、可审计、可报告的图执行系统。

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> Runner
  -> DAG Runtime
  -> Cache
  -> RunSnapshot
  -> HTML Report / CLI / E2E Gate
```

## Current Scope

- M00-M20 负责框架基础设施：schema、manifest、typed pins、graph、compiler、runtime、cache、snapshot、command/python worker、control flow、payload/adapter interpreter、mapping、Runner、CLI/report、version governance、E2E gate。
- SDK Toolchain 和 Process Pool 是 post-M20 基础设施收口切片，不是新的 M21。
- UI/React Flow 是后续产品界面层，不再作为当前 M18 主线。

## Non-goals

- 不在 Core 中定义统一水声物理 payload。
- 不把 Bellhop、RAM、Kraken、PE、AI provider 的专属字段硬编码进 M00-M20。
- 不让 CLI、UI、SDK、Python 或 Command 绕过 Runner/Compiler/Runtime/RunSnapshot。
- 不用 YAML 作为 runtime payload 或 cache/snapshot 真相。

## Invariants

- Graph 是用户表达层，Runtime 不直接执行 Graph，必须先编译成 ExecutionPlan。
- Runner 是产品 API，CLI/UI/SDK 应通过 Runner 或 Runner 产物交互。
- RunSnapshot 是报告事实源，不读取临时日志拼报告。
- Adapter 是一等模块，官方、社区、供应商 adapter 同一套 manifest、registry、validation、cache、diagnostic、snapshot 规则。
- 进程级插件默认隔离；进程池只是 opt-in 性能优化。
