# PBE-09 Repository Split Gate

Date: 2026-07-17

Status: Implementing; Local Product Closure Verified

## Scope

本门禁位于 PBE-09A Portable Alpha 与 PBE-09B Production Certification 之间。目标是把 monorepo 的实现职责变为五个独立维护仓库，同时保持产品执行链和 Framework 历史可审计。

## Baseline And Migration

- 基线提交：`d777250ad9a446b15160c0f552bccfeb68575621`。
- 基线标签：`series-split-baseline-v0.0.1-alpha.1`。
- Service subtree 历史：`c0b3afe`。
- Studio subtree 历史：`4ac7ff0`。
- Framework 不重写公开历史，只在 `pbe1-production-engine` 删除后续不再维护的目录。
- Distribution 作为新仓建立，不伪造不存在的 monorepo 子目录历史。

## Product Boundary

```text
OpenOcean-Framework-Studio
-> openocean.service.rest.v1
-> OpenOcean-Framework-Service
-> openocean.app_host.control.v1 / NDJSON stdio
-> OpenOcean-Framework-Core AppHost
-> OpenOceanEngine / Runner
-> .apkg Process Plugin
```

关键规则：

- Service 不依赖 Framework 源码树，只依赖 AppHost 制品与控制契约。
- Studio 不手工维护后端 DTO，只消费锁定的 OpenAPI 制品。
- Distribution 不通过 sibling 源码的隐式路径组装产品，只按 lock 读取精确组件。
- Framework 不保留 `py/`、`ui/` 和产品发行脚本的当前副本。
- 本切片不引入 pybind，不新增第二条生产运行路径。

## Local Evidence

- Framework 原生构建成功，CTest `97/97`。
- AppHost contract 可执行探针返回 `openocean.app_host.control.v1` 与 80 条命令。
- Service fresh clone pytest `42 passed, 1 intentional skip`，OpenAPI 为确定性 LF 字节；PyInstaller onedir 可启动。
- Studio fresh clone Vitest `55/55`、Playwright `4/4`、production build 通过，OpenAPI 生成后工作区无漂移。
- OOB 外部 SDK 构建与插件测试 `3/3`。
- Distribution lock 校验通过。
- 最终 lock `60f03bf` 已在四个 fresh clone 上通过 commit、版本、source archive 与 OpenAPI 摘要校验。
- 便携认证已在中文和空格路径完成 OOB -> SHD 浏览器 E2E、目录移动后重启、优雅关闭和资源归零。
- 认证 ZIP 为 83,229,326 bytes；真实 SHD 为 4,092,088 bytes，Snapshot 与 HTML Report 均已生成。

## Failure Policy

- `gh` 未认证时停止远端创建，不把本地仓伪装成已发布。
- remote 拒绝 non-fast-forward 时停止，不自动 pull、merge 或 rebase。
- commit/version/digest/OpenAPI 漂移时 Distribution fail-closed。
- 新仓验证通过前不删除 Framework 当前副本；该前置条件现已满足。
- PBE-09B 未完成前，PBE-09 不得标记 `Verified` 或 `Production Closed`。

## Exit Criteria

1. 三个新 Private 仓库在 `OpenOceanAcoustic` 组织创建，默认分支为 `main`。
2. Framework、Service、Studio、Distribution、docs 和 OOB README 均明确系列职责。
3. 四个独立 fresh clone 通过各自门禁，不依赖 sibling 源码。
4. Distribution 最终 lock 对精确 commit 和摘要校验通过。
5. 最终便携产品复现安装 OOB、Studio 编排、Validate、Run、SHD、Snapshot、Report、资源归零与优雅关闭。
6. PBE-09 状态保持 Implementing，PBE-09B 继续 Pending。
