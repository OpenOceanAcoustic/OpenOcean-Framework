# 当前事实源

> 2026-09-13 单仓迁移：当前开发入口为
> [OpenOcean-Framework](https://github.com/OpenOceanAcoustic/OpenOcean-Framework)。
> Core、Service、Studio、Distribution、Docs 已合并；插件和算法仓继续独立。
> 当前目录与验收边界见 [单仓迁移说明](MONOREPO_MIGRATION.md)。

这里保存当前有效的 OpenOcean Framework 文档。历史文档已经压缩到 `归档/2026-06-27_历史文档压缩归档/`；M20 后启用日期开发更改日志，旧式散落计划暂放到 `预归档/`。

## 权威文件

| 文件 | 内容 |
| --- | --- |
| `CODE_FACT_BASELINE.md` | 当前代码事实基线：目标、模块、公共类、工具、测试。 |
| `FRAMEWORK_CANONICAL_DESIGN.md` | 当前通用蓝图式仿真框架设计方案和边界。 |
| `ACCEPTANCE_STANDARDS.md` | 构建、测试、覆盖率、E2E、文档、安全验收标准。 |
| `HISTORICAL_MILESTONE_LEDGER.md` | M00-M20 历史里程碑、提交线索、口径迁移。 |
| `CURRENT_M00_M20_ROADMAP.md` | M00-M20 当前状态和下一步边界。 |
| `POST_M20_DEVELOPMENT_CHANGELOG.md` | M20 后基础设施切片的日期开发更改日志入口。 |
| `SDK_AND_PLUGIN_INFRASTRUCTURE.md` | SDK、interface_bind、plugin builder、apkg、installer。 |
| `PROCESS_PLUGIN_RUNTIME.md` | Command/Python/ProcessPool 进程级运行边界。 |
| `M20_PLUS_N_ACOUSTIC_DOMAIN_BACKLOG.md` | 水声核心算法后开发 backlog。 |
| `后M20开发日志/` | 按日期记录 SDK、ProcessPool、Pause/Resume 等 M20 后变更。 |
| `智能体工作包/C++模块/` | M00-M20 当前 C++ 工作包。 |

## 使用规则

新任务先读这里。归档和预归档文件不参与默认规划，不作为当前验收标准。

文档与代码冲突时，以代码事实为准，并同步修正文档；文档之间冲突时，以 `CODE_FACT_BASELINE.md`、`FRAMEWORK_CANONICAL_DESIGN.md`、`ACCEPTANCE_STANDARDS.md`、`POST_M20_DEVELOPMENT_CHANGELOG.md` 和 `AGENTS.md` 为准。
