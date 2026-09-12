# OpenOcean Studio

> 当前模块位于 [OpenOcean-Framework/studio](https://github.com/OpenOceanAcoustic/OpenOcean-Framework/tree/main/studio)。
> 本目录可独立构建；原独立仓说明保留作迁移前参考，当前仓库结构以[根 README](../README.md)为准。


**OpenOcean Blueprint Simulation Platform**

本仓库是 OpenOcean 蓝图式仿真平台系列的一个组成部分。

OpenOcean Studio 是 React Flow 蓝图工作台。它通过同源 `/api` 调用 OpenOcean Service，
用于项目资产、插件节点、数据连线、混合控制流、运行、调试、Trace 和报告的可视化操作。

## 职责边界

本仓库负责：

- 模板驱动的插件卡片、字段 socket 和内嵌输入控件；
- Dataflow DAG 与 Hybrid Token 控制流作者体验；
- Project、Undo/Redo、运行状态、Console、Debugger 和 Trace 视图；
- 消费锁定的 `openocean.service.rest.v1` OpenAPI 并生成 TypeScript DTO；
- 静态 Web 制品和 mock-service 浏览器验收。

本仓库禁止承担：

- 不实现 GraphCompiler、Runner、控制流或缓存语义；
- 不直接调用 AppHost、Engine、插件进程或共享内存；
- 不硬编码 OOB、水声字段或插件显示名称；
- 不组装便携产品，不维护 FastAPI 服务进程。

## 系列架构

```text
Studio -> Service -> AppHost -> Engine -> Process Plugin
```

系列仓库：

- [OpenOcean-Framework-Core](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Core)：C++ Engine、AppHost、SDK、Builder、Installer。
- [OpenOcean-Framework-Service](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Service)：FastAPI 与本地 AppHost 生命周期。
- [OpenOcean-Framework-Studio](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Studio)：本仓库。
- [OpenOcean-Framework-Distribution](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Distribution)：产品锁、便携发行和真实 OOB E2E。
- [OpenOcean-Framework-Docs](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Docs)：系列架构、里程碑与审计材料。

## 兼容矩阵

| 组件/协议 | 当前版本 |
| --- | --- |
| Studio | `0.0.1-alpha.1` |
| REST contract | `openocean.service.rest.v1` |
| Runtime config | `openocean.studio.runtime_config.v1` |
| Node.js | `22` |

`contracts/openapi.lock.json` 固定 Service commit、REST contract 和 OpenAPI SHA256。
Distribution 可在发行时替换 `openocean-studio-config.json`，但 v1 只接受同源路径或 loopback HTTP(S)。

## 构建与测试

```powershell
npm ci
npm run check:api
npm run test
npm run build
npm run test:e2e
```

开发服务：

```powershell
$env:OPENOCEAN_API_TARGET='http://127.0.0.1:8765'
npm run dev
```

## 状态与许可证

当前为 `0.0.1-alpha.1` 内部评估版本。正式开源许可证尚未拍定；PBE-09B
完成前不应把该仓库作为生产发行物公开发布。
