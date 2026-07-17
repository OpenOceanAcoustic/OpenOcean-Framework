# OpenOcean Framework

## OpenOcean Blueprint Simulation Platform

本仓库是 OpenOcean 蓝图式仿真平台系列的一个组成部分。

`OpenOcean-Framework-Core` 提供平台的原生 C++ 引擎与插件基础设施：蓝图文档、编译器、执行计划、Runner、DAG/混合控制流运行时、上下文、缓存、RunSnapshot、Trace、进程插件、Stable ABI、共享 Artifact、SDK、Official Builder、Installer、APKG Validator 与 AppHost。

## 职责边界

本仓库负责：

- C++ Core、`OpenOceanEngine` 与 `openocean_app_host`；
- SDK、`interface_bind`、Stable ABI 与进程 Worker 协议；
- `.apkg` 构建、校验、安装和运行时解析；
- Core、SDK 和原生工具的 CMake 构建及质量门禁；
- 发布 `openocean.app_host.control.v1` 控制契约。

本仓库不负责：

- FastAPI REST 服务与 Python 进程管理；
- React Flow Studio 用户界面；
- 产品版本、便携发行组装和跨仓库产品 E2E；
- OOB、SHD 或其他领域插件的物理语义；
- 通过 pybind 暴露第二条生产执行路径。

## 系列仓库

| 仓库 | 职责 |
| --- | --- |
| [OpenOcean-Framework-Core](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Core) | C++ Core、AppHost、SDK、Builder、Installer、Stable ABI |
| [OpenOcean-Framework-Service](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Service) | FastAPI、本地 AppHost 进程管理、REST/OpenAPI |
| [OpenOcean-Framework-Studio](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Studio) | React Flow 蓝图工作台 |
| [OpenOcean-Framework-Distribution](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Distribution) | 产品锁、便携发行与跨仓库 OOB E2E |
| [OpenOcean-Framework-Docs](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Docs) | 系列架构、里程碑与审计文档 |

参考领域插件：[OpenOcean-Framework-Plugin-Bellhop](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Plugin-Bellhop)。它只消费导出的 SDK，不向 Framework Core 反向引入水声物理契约。

## 架构链

```text
OpenOcean Studio
-> OpenOcean Service
-> openocean_app_host interactive
-> OpenOceanEngine / Runner
-> Process Plugin (.apkg)
```

Studio 不直接调用 Runner；Service 通过版本化 NDJSON 控制契约管理常驻 AppHost；插件只通过 Stable ABI、PayloadEnvelope 与 ArtifactDescriptor 跨越进程边界。运行审计事实由 RunSnapshot 产生。

## 兼容矩阵

| 契约 | 当前版本 | 所有者 |
| --- | --- | --- |
| 产品组件版本 | `0.0.1-alpha.1` | 各组件独立维护 |
| AppHost control | `openocean.app_host.control.v1` | Framework |
| Service REST | `openocean.service.rest.v1` | Service |
| Stable ABI | 独立版本化 | Framework |
| Process Worker | 独立版本化 | Framework |
| Plugin PackageSpec | 独立版本化 | Framework |

产品级组合必须由 `OpenOcean-Framework-Distribution` 的 `openocean.distribution.lock.v1` 锁定组件 commit、版本、契约和制品摘要。

## 构建与测试

```powershell
cmake --preset gcc-debug --fresh
cmake --build --preset gcc-debug
ctest --preset gcc-debug --output-on-failure
```

导出的 SDK 位于对应 preset 的 `bin/<preset>/sdk/`。外部插件工程不得引用本仓库私有源码或构建目录。

查看 AppHost 控制契约：

```powershell
bin/gcc-debug/openocean_app_host.exe contract --json
```

## 当前状态

当前版本为 `0.0.1-alpha.1`，用于内部评估和跨仓库闭环验证，尚未达到 PBE-09B Production Certification。项目许可证尚未最终拍定；在正式公开发行前必须完成许可证、覆盖率、sanitizer、MSVC 与长时可靠性认证。
