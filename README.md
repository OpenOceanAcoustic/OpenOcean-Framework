# OpenOcean Framework Docs

## OpenOcean Blueprint Simulation Platform

本仓库是 OpenOcean 蓝图式仿真平台系列的一个组成部分，负责系列架构、里程碑、设计边界、验收矩阵和审计证据。

它不是代码仓库，也不承担 Framework、FastAPI、Studio 或便携发行实现。历史归档只用于追溯；当前开发必须优先读取代码事实、`AGENTS.md` 和 `当前/` 下的事实源。

## 系列仓库

| 仓库 | 职责 |
| --- | --- |
| [OpenOcean-Framework-Core](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Core) | C++ Core、AppHost、SDK、Builder、Installer、Stable ABI |
| [OpenOcean-Framework-Service](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Service) | FastAPI、本地 AppHost 进程管理、REST/OpenAPI |
| [OpenOcean-Framework-Studio](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Studio) | React Flow 蓝图工作台 |
| [OpenOcean-Framework-Distribution](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Distribution) | 产品版本、组件锁、便携发行和跨仓库 OOB E2E |
| [OpenOcean-Framework-Docs](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Docs) | 系列架构、里程碑和审计文档 |

参考领域插件：[OpenOcean-Framework-Plugin-Bellhop](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Plugin-Bellhop)。它是 SDK 外部消费者，不定义 Framework Core 语义。

## 架构链

```text
OpenOcean Studio
-> OpenOcean Service
-> openocean_app_host interactive
-> OpenOceanEngine / Runner
-> Process Plugin (.apkg)
```

运行事实以 RunSnapshot 为准。Service 通过版本化 NDJSON AppHost contract 调用 Framework；Studio 通过固定 OpenAPI 契约调用 Service；Distribution 用组件锁组装产品。

## 当前阅读顺序

1. [AGENTS.md](AGENTS.md)：长期思想钢印、事实优先级和禁止偏移项。
2. [系列仓库导航](当前/OPENOCEAN_SERIES_REPOSITORIES.md)：拆仓后职责、契约和维护边界。
3. [代码事实基线](当前/CODE_FACT_BASELINE.md)：当前实现事实。
4. [总体设计](当前/FRAMEWORK_CANONICAL_DESIGN.md)：通用蓝图式仿真引擎边界。
5. [验收标准](当前/ACCEPTANCE_STANDARDS.md)：构建、测试、覆盖率、E2E 和安全门禁。
6. [PBE-1 总里程碑](当前/宏大里程碑/PBE-1_Production_Blueprint_Engine/README.md)：生产收口路线。
7. [PBE-1 状态](当前/宏大里程碑/PBE-1_Production_Blueprint_Engine/STATUS.md)：阶段证据与阻塞项。
8. [Post-M20 开发日志](当前/POST_M20_DEVELOPMENT_CHANGELOG.md)：按日期追加的实现记录。

## 职责边界

- Core 不定义统一水声物理 payload；OOB、SHD 和其他领域语义属于插件。
- `.apkg`、Stable ABI、Process Worker、AppHost control 和 REST contract 独立版本化。
- FastAPI 生产控制链继续使用常驻 AppHost NDJSON 管道，本轮拆仓不引入 pybind。
- Distribution 是唯一产品组装者；Framework 不再承载 Service、Studio 或便携发行脚本。
- SDK、进程池和横向基础设施不是新的 M21；PBE-1 是 M00-M20 后的生产收口。

## 当前状态

组件当前处于 `0.0.1-alpha.1` 内部评估阶段。PBE-09A 便携 Alpha 已验证；系列拆仓正在 PBE-09A 与 PBE-09B 之间收口。许可证、覆盖率、sanitizer、MSVC 和长时 soak 尚未全部关闭，因此不得标记 `Production Closed`。

## 归档规则

`归档/` 与 `预归档/` 仅为只读历史证据。若归档内容与代码或 `当前/` 冲突，以当前代码和当前事实源为准。除非用户明确要求追溯历史，不得把归档方案当作新的实现要求。
