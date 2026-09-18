# 五仓迁移记录

日期：2026-09-13。目标：`OpenOceanAcoustic/OpenOcean-Framework`，私有仓库。

## 完成范围

Core 的根目录与原生构建布局保留；Service、Studio、Distribution 分别进入
`service/`、`studio/`、`distribution/`，Docs 进入 `docs/framework/`。
全部源 main 历史以非 squash 合并保留，源提交也通过 `archive/<component>/main` 提供。
来源见 [sources.json](sources.json)，仍存在路径调整的文件见 [relocations.json](relocations.json)。
导入瞬间所有外来子树与源仓 Git tree 相等；后续迁移适配单独提交。

5 个源仓没有 Issue、PR、Release、tag、Wiki、Actions secret、Actions variable 或 webhook。
旧 Actions 执行历史留在归档仓。插件、算法、本地构建产物、node_modules、仿真数据没有迁入。
本地另保存了 5 份 Git bundle 备份。旧仓归档安排在新仓推送及独立克隆核验之后。

## 本轮适配

- 根级 CI 分别执行 Studio、产品契约、Windows 原生及同提交 Service 集成。
- 原组件 workflow 已由根 `.github/workflows/` 取代；迁移后的文本副本已删除，原文仍可从源提交和 archive 分支读取。
- 根 CMake preset 使用调用环境工具链；复制式 SDK 仅在 MinGW 构建。
- 修正一个非 Windows 分支未使用参数的 Werror 构建错误，无运行语义变化。
- Service 文档门禁改为读取同仓文档。
- Studio OpenAPI 锁和 Distribution 来源锁升级为 v2，发行时记录同一主仓 HEAD。
- 外部插件使用精确 commit/tree；旧锁保存在 `distribution-lock-before.json`。
- 真实 E2E 编排统一到 Distribution，删除个人开发机与旧单体目录假设。
- SDK/ABI、物理 schema、cache key、Runner、Snapshot 等契约未重定义；本轮无水声算法角色变化。

## 本地验证

环境：Ubuntu 26.04、GCC 15.2、CMake 4.2.3、Node 22.22.1、Python 3.14.4。

| 门禁 | 结果 |
| --- | --- |
| 原仓历史可达性、源 tree 校验、文件迁移位置 | 通过 |
| Studio API 生成与消费快照 | 通过 |
| Studio 单元测试 | 55/55 |
| Studio 生产构建 | 通过 |
| Studio 浏览器壳层 | 4/4 |
| Service 当前文档门禁 | 3/3，包含同仓文档 |
| 新产品锁与负面测试 | 5/5 |
| 锁定外部插件 commit/tree 校验 | 通过；仅来源验证，未运行算法 |
| Core 严格根构建，Werror=ON | 通过 |
| Linux Core CTest | 88/96；8 项既有失败 |
| Service 对本次原生工具的集成 | 39/43；4 项既有失败 |

Linux 原生失败项：test_openocean_app_host、test_openocean_engine、test_openocean_cli、
test_apkg_certification、test_process_pool、test_project_asset_registry、
test_failure_artifact_materializer、test_reliability_runner。与迁移前审计失败项一致；原先
第九项是 SDK bundle，它现在明确属于 MinGW 平台门禁，Linux 不再尝试 DLL 打包。
Service 失败项仍为 CoreChain、UI ready、interactive run、hybrid process 四条原生运行链。
这些失败没有被改成跳过或通过。

本次没有执行 Windows 便携包、真实 Bellhop 计算、LCOV、sanitizer、MSVC 和长时 soak；
远端 CI 状态需要独立记录。迁移完成不等于生产认证。新 Bellhop 身份迁移与模型 pin 缺失
仍由插件及产品后续收口处理。

## 复核命令

```bash
python scripts/check_migration.py
python scripts/distribution_lock.py
python -m unittest discover -s tests -p 'test_*.py' -v
python service/scripts/export_openapi.py --check
```

前端：在 `studio/` 执行 `npm ci`、`npm run check:api`、`npm test`、`npm run build`。
原生：根执行 `cmake --preset gcc-debug`、`cmake --build --preset gcc-debug`、
`ctest --preset gcc-debug --output-on-failure`。

## 发布状态

新仓主线与五个 archive 分支已经推送。已从 GitHub 独立 fresh clone，验证源历史、
产品锁、外部插件来源解析、5 项产品契约测试、Studio schema 一致性和根 CMake 配置。
所有原始文件都有当前位置或明确的合并映射。

原架构边界检查也保留为独立 CI：已知 resource→hashing 的 1 项规则冲突仍会报告失败；
没有为了合仓而删除或放宽此规则。原扩展格式、静态分析、ASAN/UBSAN/coverage 门禁
保留在 `analysis.yml` 的 PR/手动流程。生产认证没有因此关闭。

GitHub Projects API 因令牌缺少 read:project 权限未能核验。组织看板及旧 Actions 历史
不在源码迁移范围内，旧仓保留供追溯；未删除其记录。5 个源仓已于 2026-09-13 全部归档，仓库主页指向新主仓；新仓保持 Private/可写，Plugin
保持独立且未归档。每个归档操作的仓库 ID 与结果见 [archive-results.json](archive-results.json)。

远端验证：

- [Studio](https://github.com/OpenOceanAcoustic/OpenOcean-Framework/actions/runs/34717770645)：通过。
- [产品契约与迁移](https://github.com/OpenOceanAcoustic/OpenOcean-Framework/actions/runs/34717874706)：通过。
- [架构边界](https://github.com/OpenOceanAcoustic/OpenOcean-Framework/actions/runs/34717874727)：既有规则冲突失败。
- [Windows 原生和 Service 集成](https://github.com/OpenOceanAcoustic/OpenOcean-Framework/actions/runs/34717770489)：记录时仍在构建，未计入已通过门禁。

发行锁额外验证：autocrlf=true/false/input 均通过；未锁定的新插件 HEAD 被拒绝。
本地完整克隆、构建日志、Git bundle 和原仓元数据备份位于本次工作区的
`openocean-migration-2026-09-13/`，未作为产品构建依赖或制品提交。
