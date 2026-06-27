# OpenOcean Framework Docs

本仓库是 OpenOcean Framework 的当前文档事实源。2026-06-27 已完成一次文档重建：旧评审、旧执行计划、旧网页和旧 M00-M20 草案已经进入历史归档；当前开发以代码事实、`AGENTS.md`、`当前/` 和当前 HTML 为准。

## 当前阅读顺序

1. [AGENTS.md](AGENTS.md)：长期思想钢印、事实源优先级、禁止偏移项。
2. [当前/CODE_FACT_BASELINE.md](当前/CODE_FACT_BASELINE.md)：当前代码事实基线。
3. [当前/FRAMEWORK_CANONICAL_DESIGN.md](当前/FRAMEWORK_CANONICAL_DESIGN.md)：通用蓝图式仿真框架设计。
4. [当前/ACCEPTANCE_STANDARDS.md](当前/ACCEPTANCE_STANDARDS.md)：构建、测试、覆盖率、E2E、文档和安全验收标准。
5. [当前/HISTORICAL_MILESTONE_LEDGER.md](当前/HISTORICAL_MILESTONE_LEDGER.md)：M00-M20 历史里程碑账本。
6. [当前/CURRENT_M00_M20_ROADMAP.md](当前/CURRENT_M00_M20_ROADMAP.md)：M00-M20 当前状态和边界。
7. [当前/POST_M20_DEVELOPMENT_CHANGELOG.md](当前/POST_M20_DEVELOPMENT_CHANGELOG.md)：M20 后 SDK、ProcessPool、Pause/Resume 等基础设施开发日志入口。
8. [当前/SDK_AND_PLUGIN_INFRASTRUCTURE.md](当前/SDK_AND_PLUGIN_INFRASTRUCTURE.md)：SDK、interface_bind、plugin builder、apkg、installer。
9. [当前/PROCESS_PLUGIN_RUNTIME.md](当前/PROCESS_PLUGIN_RUNTIME.md)：Command/Python/ProcessPool 进程级插件边界。
10. [当前/M20_PLUS_N_ACOUSTIC_DOMAIN_BACKLOG.md](当前/M20_PLUS_N_ACOUSTIC_DOMAIN_BACKLOG.md)：水声核心算法后开发 backlog。
11. [网页/openocean_software_architecture_demo.html](网页/openocean_software_architecture_demo.html)：架构总编 HTML。

## 当前主线

OpenOcean 当前是通用 UE5 Blueprint-like 仿真框架：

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

水声 SL/TL/NL/Receiver/Signal Processing 等核心算法不再作为 M00-M20 阻塞项。它们进入 M20+N，通过插件、payload schema、adapter、capability descriptor、SDK 和进程级运行时接入。

## 目录职责

| 路径 | 作用 |
| --- | --- |
| `当前/` | 当前有效 Markdown 事实源。 |
| `当前/后M20开发日志/` | M20 后基础设施切片的日期开发更改日志。 |
| `当前/智能体工作包/C++模块/` | M00-M20 当前 C++ 工作包。 |
| `网页/` | 当前人类预览 HTML。 |
| `归档/2026-06-27_历史文档压缩归档/` | 旧文档压缩包和 manifest。 |
| `预归档/2026-06-27_M20后原始文档预归档/` | M20 后新日志制度启用前的原始散落文档，暂不压缩。 |
| `执行计划/` | 旧式散落计划入口已停用；M20 后改读开发日志。 |

## 归档规则

归档和预归档中的文件只作为历史证据。除非用户明确要求追溯历史，否则 agent 不能把归档文件当成当前需求、当前路线图或当前验收标准。

若归档内容与 `当前/`、`AGENTS.md` 或代码事实冲突，以代码事实和当前事实源为准。
