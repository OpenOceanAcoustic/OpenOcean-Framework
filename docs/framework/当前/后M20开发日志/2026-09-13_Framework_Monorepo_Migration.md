# Framework Monorepo Migration

状态：新私有主仓已推送，fresh clone 核验通过，5 个旧仓已归档；详细验证和未完成门禁见产品根 `docs/migration/README.md`。

代码事实：Core、Service、Studio、Distribution、Docs 保留完整 main 历史后合并。
设计边界：模块职责、AppHost/REST/Stable ABI 协议、Runner/Snapshot 保持，插件与算法继续独立。
验收命令：根 `python scripts/check_migration.py`、`python scripts/distribution_lock.py`、
`python -m unittest discover -s tests -p 'test_*.py'`；Studio npm 门禁；根 CMake/CTest。
未完成项：此前审计中的 Linux 原生失败、插件模型 pin、Bellhop 产品身份迁移与 PBE-09B。
是否已提交：随单仓迁移适配提交；最终 Git SHA 和远端状态可由迁移记录及 Git 历史核对。
