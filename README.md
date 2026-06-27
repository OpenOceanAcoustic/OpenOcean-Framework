# OpenOcean Framework Docs

本仓库是 OpenOcean Framework 的当前文档事实源。2026-06-27 的文档清扫已经把旧评审、旧执行计划、旧网页和旧 M00-M20 草案压缩归档；本次重建的目标不是丢弃历史，而是把已经完成的代码事实固化为新的权威设计文档。

## 当前阅读顺序

1. [AGENTS.md](AGENTS.md)：长期思想钢印、事实源优先级、禁止偏移项。
2. [当前/CODE_FACT_BASELINE.md](当前/CODE_FACT_BASELINE.md)：当前代码事实基线，包括目标、模块、公共类、工具和测试。
3. [当前/FRAMEWORK_CANONICAL_DESIGN.md](当前/FRAMEWORK_CANONICAL_DESIGN.md)：当前通用蓝图式仿真框架设计方案。
4. [当前/ACCEPTANCE_STANDARDS.md](当前/ACCEPTANCE_STANDARDS.md)：构建、测试、覆盖率、E2E、文档和安全验收标准。
5. [当前/HISTORICAL_MILESTONE_LEDGER.md](当前/HISTORICAL_MILESTONE_LEDGER.md)：M00-M20 历史里程碑账本和口径迁移说明。
6. [当前/CURRENT_M00_M20_ROADMAP.md](当前/CURRENT_M00_M20_ROADMAP.md)：M00-M20 当前状态、边界和后续允许工作。
7. [当前/SDK_AND_PLUGIN_INFRASTRUCTURE.md](当前/SDK_AND_PLUGIN_INFRASTRUCTURE.md)：SDK、interface_bind、plugin builder、apkg、installer。
8. [当前/PROCESS_PLUGIN_RUNTIME.md](当前/PROCESS_PLUGIN_RUNTIME.md)：Command/Python/Process Pool 进程级插件边界。
9. [当前/M20_PLUS_N_ACOUSTIC_DOMAIN_BACKLOG.md](当前/M20_PLUS_N_ACOUSTIC_DOMAIN_BACKLOG.md)：水声核心算法后开发 backlog。
10. [网页/current_framework_overview.html](网页/current_framework_overview.html)：给人类快速预览的 HTML。

## 当前主线

OpenOcean 当前是通用 UE5 Blueprint-like 仿真框架。它的基础设施已经围绕下列闭环展开：

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> Runner
  -> DAG Runtime
  -> Cache
  -> RunSnapshot
  -> CLI / HTML Report / M20 E2E Gate
```

水声 SL/TL/NL/Receiver/Signal Processing 等核心算法不是 M00-M20 的阻塞项。它们进入 M20+N，通过插件、payload schema、adapter、capability descriptor、SDK 和进程级运行时接入。

## 目录职责

| 路径 | 作用 |
| --- | --- |
| 当前/ | 当前有效 Markdown 事实源。 |
| 当前/智能体工作包/C++模块/ | M00-M20 当前 C++ 工作包，按代码事实重写。 |
| 网页/ | 当前人类预览 HTML。 |
| 归档/2026-06-27_历史文档压缩归档/ | 旧文档压缩包和 manifest。 |
| index.html | 当前 HTML 入口页。 |

## 归档规则

归档中的文件只作为历史证据。除非用户明确要求追溯历史，否则 agent 不能把归档文件作为当前需求、当前路线图或当前验收标准。若归档内容与 `当前/`、`AGENTS.md` 或代码事实冲突，以代码事实和当前事实源为准。
