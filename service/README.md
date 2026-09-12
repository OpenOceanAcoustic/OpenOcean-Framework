# OpenOcean Service

> 当前模块位于 [OpenOcean-Framework/service](https://github.com/OpenOceanAcoustic/OpenOcean-Framework/tree/main/service)。
> 本目录可独立构建；原独立仓说明保留作迁移前参考，当前仓库结构以[根 README](../README.md)为准。


**OpenOcean Blueprint Simulation Platform**

本仓库是 OpenOcean 蓝图式仿真平台系列的一个组成部分。

OpenOcean Service 是本地 FastAPI 控制面。它把 REST/OpenAPI 请求映射到常驻的
`openocean_app_host interactive` NDJSON 进程，并管理该子进程的启动、健康检查与关闭。

## 职责边界

本仓库负责：

- Session、Blueprint、插件、运行、调试与运维 REST API；
- AppHost 控制契约 `openocean.app_host.control.v1` 的启动前校验；
- REST 契约 `openocean.service.rest.v1` 与固定 OpenAPI 制品；
- 本地 file-backed 服务状态和结构化错误映射；
- PyInstaller `onedir` 服务制品。

本仓库禁止承担：

- 不实现 Runner、DAG、控制流、缓存或插件执行；
- 不直接访问 ProcessPool、SharedArtifactStore 或插件 worker；
- 不解释 Blueprint、CallFrame、Trace 或 journal 的核心语义；
- 不组装最终便携产品，也不维护 Studio 组件。

## 系列架构

```text
Studio -> Service -> AppHost -> Engine -> Process Plugin
                       |          |
                       |          +-> Runner / RunSnapshot / Trace
                       +-> openocean.app_host.control.v1
```

系列仓库：

- [OpenOcean-Framework-Core](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Core)：C++ Engine、AppHost、SDK、Builder、Installer。
- [OpenOcean-Framework-Service](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Service)：本仓库。
- [OpenOcean-Framework-Studio](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Studio)：React Flow 蓝图工作台。
- [OpenOcean-Framework-Distribution](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Distribution)：产品锁、便携发行和跨仓验收。
- [OpenOcean-Framework-Docs](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Docs)：系列架构、里程碑与审计材料。

## 兼容矩阵

| 组件/协议 | 当前版本 |
| --- | --- |
| Service | `0.0.1-alpha.1` |
| REST contract | `openocean.service.rest.v1` |
| Required AppHost contract | `openocean.app_host.control.v1` |
| Python | `3.12` |

产品版本由 Distribution 注入，不能与组件版本或协议版本混用。

## 构建与测试

```powershell
python -m pip install -e ".[test,build]"
python scripts/export_openapi.py --check
python -m pytest tests -q
python -m PyInstaller openocean_service.spec --noconfirm
```

集成测试通过环境变量注入 Framework 制品：

```text
OPENOCEAN_APP_HOST
OPENOCEAN_PLUGIN_BUILDER
OPENOCEAN_MOCK_WORKER
```

运行：

```powershell
python -m openocean_service --port 8765
```

## 状态与许可证

当前为 `0.0.1-alpha.1` 内部评估版本，API 仍可能在保持契约版本规则的前提下演进。
正式开源许可证尚未拍定，不应在未完成 PBE-09B 认证前公开发布。
