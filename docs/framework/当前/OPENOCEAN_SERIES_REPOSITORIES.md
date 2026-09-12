# OpenOcean 仓库与模块事实源

日期：2026-09-13。

产品主仓为 `OpenOceanAcoustic/OpenOcean-Framework`。原 Core、Service、Studio、Distribution、Docs 均迁入，完整历史保留；旧仓转为只读归档入口。当前目录、契约和未完成项以 [MONOREPO_MIGRATION.md](MONOREPO_MIGRATION.md) 为准。

Plugin-Bellhop 与算法仓继续独立。Studio 仍通过 REST 调用 Service，Service 通过 NDJSON 管理 AppHost，Runner 和 RunSnapshot 的产品边界保持不变。

旧拆仓事实原文保存在产品根 `docs/migration/repository-split-before.md`。归档旧仓不代表生产验收完成。
