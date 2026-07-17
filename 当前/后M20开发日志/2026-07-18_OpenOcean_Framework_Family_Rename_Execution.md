# OpenOcean Framework Family Repository Rename Execution Record

日期：2026-07-18

状态：代码、契约与本地标准目录迁移已完成；GitHub 远端迁移受认证状态阻塞，Core full-suite 清理竞态仍待修复。

## 目标身份

| 组件 | 标准仓库名 | 角色 |
| --- | --- | --- |
| Core | `OpenOcean-Framework-Core` | C++ Engine、AppHost、SDK、Builder、Installer、Stable ABI |
| Service | `OpenOcean-Framework-Service` | FastAPI、AppHost 生命周期、REST/OpenAPI |
| Studio | `OpenOcean-Framework-Studio` | React Flow 蓝图工作台 |
| Distribution | `OpenOcean-Framework-Distribution` | 产品锁、便携发行、跨仓 E2E |
| Docs | `OpenOcean-Framework-Docs` | 架构、里程碑与审计事实 |
| Bellhop Plugin | `OpenOcean-Framework-Plugin-Bellhop` | 外部 SDK 消费者与 Reference Domain Plugin，不向 Core 引入领域语义 |

产品名 `OpenOcean`、C++ namespace、原生 target、AppHost/REST contract、Stable ABI、worker protocol、PackageSpec、plugin/schema ID 均未改名。

## 提交事实

| 仓库 | 提交 | 内容 |
| --- | --- | --- |
| Core | `b2d9407` | 系列导航、Issue tracker、docs 路径与 Python worker 模板切换 |
| Service | `66332b4` | 系列导航、Core release 源与 Docs sibling 路径切换 |
| Studio | `7d50293` | 系列导航与 Service OpenAPI lock 仓库坐标切换 |
| Distribution | `a60e010` | 仓库坐标、默认 sibling 路径及组件 lock 切换 |
| Distribution | `aba27c9` | OOB 身份提交后的 lock 摘要刷新 |
| OOB | `3afaaae` | 系列导航与 SDK 示例路径切换 |
| Docs | `67ca176` | 当前事实源、PBE-09 文档与审计 HTML 链接切换 |
| Core | `e4ffa85` | 参考插件仓库链接切换为 Bellhop 标准名称 |
| Studio | `6623b35` | 真实 E2E 默认插件目录切换为 Bellhop 标准名称 |
| Bellhop Plugin | `3fb89a2` | 仓库标题与 SDK-only 领域插件身份切换 |
| Distribution | `5a61db2` | BOM 角色、脚本参数、CI 与锁摘要切换为 Bellhop 插件名称 |

Docs 设计和计划提交为 `b12d0ec`、`6f744b7`。

## Distribution Lock

| 组件 | Commit | Source archive SHA256 |
| --- | --- | --- |
| Framework | `e4ffa85ccf8aac42e8062bc90b5156a9435706ce` | `01ee215afed1fa35b37e96e4f0ff2d044fc925150681c88d60c4de8b29c0a15f` |
| Service | `66332b48f45478e9433e845296f779491bdf550e` | `6c778de639d294a2b77e82221d78b39bcead4e44ce2dfe2abcbf7fe2b5a056dd` |
| Studio | `6623b354395d0b6b11ce12c43c5ab7e1364565bb` | `53a694929291dc11231e8dc3b17b6976a54e1311730e7b663b21af9fce490cf1` |
| Bellhop Plugin | `3fb89a2ae06225d91bebfc0562aa0f74c01b6230` | `821e33be48b2cacbbf10c8d12985dadffc5ed78de40979bd72a0ac496c776eae` |

Component keys 为 `framework/service/studio/bellhop_reference_plugin`；运行期插件与 schema ID 不随 BOM 角色改名。

## 验证证据

- Core：Debug 构建通过。两次全量 CTest 均为 96/97；失败项所有功能检查及资源归零均通过，但 Windows 删除 isolation root 时均遇到句柄占用；`test_apkg_certification` 定向复跑 1/1 通过。当前证据表明这是 full-suite 清理竞态，不得按一次性偶发忽略。
- Service：固定 OpenAPI 检查通过，pytest 43/43 通过。
- Studio：OpenAPI lock 检查通过，Vitest 55/55 通过，TypeScript 与 Vite production build 通过。
- Distribution：`Test-DistributionLock.ps1` 验证 4/4 组件及 OpenAPI 摘要通过；独立 test wrapper 通过。
- 当前源文件扫描未发现旧仓库名；迁移设计和计划中保留的旧名称只用于描述 `old -> new`。

## 本地目录状态

标准仓库目录已经完成硬切换：

```text
OpenOcean-Framework-Core
OpenOcean-Framework-Service
OpenOcean-Framework-Studio
OpenOcean-Framework-Distribution
OpenOcean-Framework-Docs
OpenOcean-Framework-Plugin-Bellhop
```

Core 与 Docs 的 linked worktree 已通过 Git 官方 `worktree repair` 修复，当前拓扑为：

```text
OpenOcean-Framework-Core
  -> .codex-worktrees/OpenOcean-Framework-Core-pbe1

OpenOcean-Framework-Docs
  -> .codex-worktrees/OpenOcean-Framework-Docs-pbe1
```

旧顶层 `OpenOcean-Framework` 不再包含 `.git`，其未跟踪构建、日志和 workspace 生成物已完整移动到：

```text
.codex-tmp/legacy-OpenOcean-Framework-generated
```

旧 `.codex-worktrees/OpenOcean-Framework-pbe1` 同样不再包含 `.git`，只剩覆盖率、构建和运行生成物。现有进程仍持有其中的目录句柄，因此暂未移动。该目录不是 Git 仓库，不得作为源码或构建事实源；句柄释放后可整体迁入 `.codex-tmp`，无需提交或删除其内容。

改名后的 Distribution lock 已从 `OpenOcean-Framework-Core-pbe1`、Service、Studio 和 Bellhop 插件新路径重新计算并通过，4 个组件的 commit 与源码归档 SHA256 与锁文件完全一致。

## 远端状态

`gh auth status` 显示当前未登录 GitHub。新远端仓库尚未创建，现有 Core/Docs remote 仍指向旧仓；Service、Studio、Distribution、Bellhop Plugin 尚未绑定远端。后续必须先执行 `gh auth login`，然后创建或重命名六个 Framework 系列远端、更新 remote/upstream 并逐仓推送。不得创建旧名兼容仓库或静默保留双写远端。

## 收口条件

1. 修复 APKG certification full-suite 清理竞态，并在新标准路径取得 Core 97/97；Service 43 项 pytest、Studio 55 项 Vitest/build 和 Distribution lock gate 已在改名后的独立仓路径通过。
2. GitHub 登录后创建或重命名六个 Framework 系列仓库，重绑 remote/upstream 并推送。
3. 从新远端 fresh clone，执行 Distribution 跨仓发行门禁。
4. 非阻塞清理项：相关进程释放目录句柄后，将旧 PBE worktree 的生成物外壳整体移入 `.codex-tmp`。

以上条件全部满足前，本切片不得标记为 Remote Verified。
