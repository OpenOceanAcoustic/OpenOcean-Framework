# OpenOcean Framework 架构文档

本目录由原 OpenOcean-Framework-Docs 完整迁入，包含当前事实源、里程碑、网页预览、预归档和压缩归档。

当前产品仓库为 [OpenOcean-Framework](https://github.com/OpenOceanAcoustic/OpenOcean-Framework)。请先阅读 [AGENTS.md](AGENTS.md)、[单仓迁移说明](当前/MONOREPO_MIGRATION.md)、[代码事实基线](当前/CODE_FACT_BASELINE.md) 和 [PBE 状态](当前/宏大里程碑/PBE-1_Production_Blueprint_Engine/STATUS.md)。

产品组件在 `cpp/`、`service/`、`studio/`、`distribution/` 中独立分层。原拆仓设计保留作历史证据；插件及算法继续独立，通过 SDK/Stable ABI 接入。

当前仍为 Alpha。仓库合并和归档不代表 PBE-09B、覆盖率、sanitizer、MSVC 或长时 soak 已完成。
