# OpenOcean Distribution

**OpenOcean Blueprint Simulation Platform**

本仓库是 OpenOcean 蓝图式仿真平台系列的一个组成部分。

OpenOcean Distribution 是唯一的产品组装者。它锁定 Framework、Service、Studio
和 Reference OOB Plugin 的精确提交与制品摘要，并生成可移动的 Windows 便携发行包。

## 职责边界

本仓库负责：

- 产品版本 `0.0.1-alpha.1` 和 `openocean.distribution.lock.v1`；
- 跨仓库制品验证、插件认证、PE 依赖闭包和发行 staging；
- 自包含 Service、Studio 静态制品和 bundled `.apkg` 的组装；
- 中文/空格路径、移动后重启及 OOB -> SHD 真实浏览器 E2E。

本仓库禁止承担：

- 不实现 C++ Engine、REST 业务语义或 Studio 编辑功能；
- 不修改组件源码来绕过不兼容契约；
- 不使用浮动分支或未校验摘要组装产品；
- 不把 OOB 水声语义写回 Framework Core。

## 系列架构

```text
Studio -> Service -> AppHost -> Engine -> Process Plugin
   \______________________________________________/
                    Distribution
```

系列仓库：

- [OpenOcean-Framework-Core](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Core)
- [OpenOcean-Framework-Service](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Service)
- [OpenOcean-Framework-Studio](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Studio)
- [OpenOcean-Framework-Distribution](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Distribution)
- [OpenOcean-Framework-Docs](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Docs)
- [OpenOcean-Framework-Plugin-Bellhop](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Plugin-Bellhop)：Bellhop Reference Domain Plugin。

## 兼容矩阵

| 事实 | 当前版本 |
| --- | --- |
| Product | `0.0.1-alpha.1` |
| Distribution lock | `openocean.distribution.lock.v1` |
| AppHost control | `openocean.app_host.control.v1` |
| Service REST | `openocean.service.rest.v1` |
| Studio runtime config | `openocean.studio.runtime_config.v1` |

## 锁校验与发行

fresh clone 先安装本仓库锁定的浏览器验收依赖：

```powershell
npm ci
npm exec playwright install chromium
```

```powershell
powershell -NoProfile -ExecutionPolicy Bypass `
  -File scripts/Test-DistributionLock.ps1 `
  -FrameworkRoot <framework-clone> `
  -ServiceRoot <service-clone> `
  -StudioRoot <studio-clone> `
  -BellhopPluginRoot <bellhop-plugin-clone>
```

发行脚本只接受四个独立 checkout，不依赖固定的开发机路径。组装结果、ZIP、SHA256、
组件 BOM、插件认证和 portable E2E 报告写入被忽略的 `artifacts/`。

## 状态与许可证

当前为 `0.0.1-alpha.1` 内部评估发行。正式许可证尚未拍定，PBE-09B
覆盖率、sanitizer、MSVC 与长时 soak 完成前不得标记为 Production Closed。
