# OpenOcean 系列仓库事实源

Date: 2026-07-17

Status: Local Split Verified; Private GitHub Publication Pending

## 1. 目的

OpenOcean 已从单体开发仓库拆分为独立维护的组件系列。拆分不改变产品主链路，也不重写 Framework 的公开历史：

```text
Studio -> Service -> AppHost -> Engine -> Plugin
```

拆分基线固定为 Framework 提交 `d777250ad9a446b15160c0f552bccfeb68575621`。Service 和 Studio 使用 `git subtree split` 保留各自目录历史；Framework 只在新分支删除当前副本，历史提交仍可追溯。

## 2. 仓库职责

| 仓库 | 应承担 | 禁止承担 |
| --- | --- | --- |
| OpenOcean-Framework-Core | C++ Core、AppHost、SDK、Builder、Installer、Stable ABI | FastAPI、React UI、产品发行组装、领域物理契约 |
| OpenOcean-Framework-Service | FastAPI、AppHost 生命周期、REST/OpenAPI | 直接调用 Runner/Pool/Worker、解释蓝图运行语义 |
| OpenOcean-Framework-Studio | 蓝图编辑、运行/调试可视化、OpenAPI 客户端 | 手写第二套后端 DTO、直接调用 AppHost 或 Runtime |
| OpenOcean-Framework-Distribution | 产品版本、组件锁、staging、便携认证、跨仓 OOB E2E | 成为新的业务运行时或复制各组件源码 |
| OpenOcean-Framework-Docs | 设计、里程碑、审计与验收事实 | 承载可执行实现或以历史归档覆盖当前代码事实 |
| OpenOcean-Framework-Plugin-Bellhop | Bellhop Reference Domain Plugin、OOB/SHD 语义 | 将领域类型和字段反向固化进 Framework Core |

## 3. 稳定契约

| 契约 | 版本 | 提供者 | 消费者 |
| --- | --- | --- | --- |
| AppHost control | `openocean.app_host.control.v1` | Framework | Service |
| Service REST | `openocean.service.rest.v1` | Service | Studio |
| Studio runtime config | `openocean.studio.runtime_config.v1` | Distribution | Studio |
| Distribution lock | `openocean.distribution.lock.v1` | Distribution | 产品构建与认证 |
| Stable ABI / Worker / PackageSpec | 独立版本 | Framework | SDK 插件与 Distribution |

FastAPI 仍通过常驻 `openocean_app_host interactive` 的 stdin/stdout NDJSON 管道连接 C++ Engine。pybind 只保留为未来可选 Python SDK，不进入生产控制链。

## 4. 当前本地提交

| 组件 | 提交 | 事实 |
| --- | --- | --- |
| Framework | `5b69fbe` | 保留 C++ 与原生工具，并收口 Windows 安装深路径下的 SDK stub 命名 |
| Service | `8ae71b5` | 独立 FastAPI、确定性 LF OpenAPI、PyInstaller onedir |
| Studio | `7074a07` | 独立 React 项目、OpenAPI lock、生成 DTO 与运行期配置 |
| Distribution | `5b17863` | 锁定最终组件摘要，并显式安装本仓独立浏览器验收依赖 |
| Bellhop Reference Plugin | `3fb89a2` | SDK-only 领域插件边界与标准仓库身份 README |

远端 Private 仓库创建与推送必须在 `gh auth login` 成功后执行；认证失败时不得伪装成已发布，也不得自动改写远端历史。

## 5. 版本规则

- Framework、Service 和 Studio 独立维护组件 `VERSION`，当前均为 `0.0.1-alpha.1`。
- Distribution 独占产品版本 `0.0.1-alpha.1`。
- OOB 插件使用独立插件版本。
- 产品锁必须记录 repository、commit、component version、contract version 和 source/artifact digest。
- `/api/contract` 同时报告产品、Framework、Service、Studio 和协议版本，禁止混成单一版本字符串。

## 6. 跨仓门禁

- 任一仓 fresh clone 后不得依赖 sibling 源码目录。
- Service 遇到不兼容 AppHost contract 必须 fail-closed。
- Studio OpenAPI 生成后工作区必须无差异。
- Distribution lock 的 commit、版本或 digest 不匹配必须失败。
- 便携产品必须复现 OOB Compute -> SHD Writer、Snapshot、Report、资源归零和优雅关闭。
- Private CI 只使用只读 fine-grained token `OPENOCEAN_SERIES_READ_TOKEN`。

## 7. 未完成项

- GitHub Private 仓库创建、remote 配置与首次推送。
- PBE-09B 的覆盖率、sanitizer、MSVC、1 h/8 h soak 和许可证决策。
