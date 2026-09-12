# Historical Milestone Ledger

Date: 2026-06-27

本文件记录过去开发形成的事实账本。它不是旧计划的复刻，而是把历史提交和当前口径对齐，说明哪些已经成为框架事实，哪些被迁移到 M20+N。

## Commit Trail

| Milestone | Representative commits | Current meaning |
| --- | --- | --- |
| M00/M01 | `cceeea3`, `19ae1c0`, `387ca23` | 基础设施、核心值类型、早期水声类型与审计修复。 |
| M02/M03 | `02cf525`, `a81af1d` | Schema、Plugin Manifest、Blueprint Graph 表达层。 |
| M04/M05 | `3d46b13`, `6afb2b0` | PinType、GraphCompiler、ExecutionPlan v0。 |
| M06/M07 | `b9a0e45`, `0deeb89`, `659a4ab` | Runtime 执行、builtin nodes、最小联通路径。 |
| M10/M11 | `ff3e520`, `503b696`, `f17c076`, `158efe8` | Cache fingerprint、runtime cache、RunSnapshot provenance。 |
| M08/M09 | `1043ec9`, `1d7d632`, `16975f4`, `f9eae8f`, `6fcf0c7` | Command Runtime、Python Worker pipe contract、artifact/provenance。 |
| M12 | `690b4b2`, `ab21d8f`, `875b349` | Control flow core、compile to snapshot、runtime 收口。 |
| M13 | `57d04ce`, `86fef9c` | Payload/adapter contracts 和 compiler 集成。 |
| M14 | `12ea9a6`, `92697d2` | Editor exporter / plugin SDK slice；旧具体声场模型 wrapper 口径不再作为 Core 主线。 |
| M15 | `a403fb4`, `6de274f`, `b0f9ab5` | Artifact descriptor runtime contract、Python/Command artifact bridge。 |
| M16 | `5928746`, `502494e`, `5bfb6eb` | Declarative mapping contract、runtime interpreter、edge-level 持久化。 |
| M17 | `dde6ce7` | Runner API 成为产品入口。 |
| M18 | `ee32406` | CLI validate/run/report 和 RunSnapshot HTML report。 |
| M19 | `c70018a` | Version governance、schema migration、safe reload。 |
| M20 | `7c73664` | C++ E2E Regression Gate。 |
| SDK slice | `8206e12` | SDK Toolchain v1、interface_bind、apkg、installer。 |
| Process slice | `f3fbf4f` | Safe local ProcessPool v1 基础设施。 |

## Historical Reframing

早期文档以水声仿真、被动声纳方程、具体声场模型包装和接收端声学数据生成为主要叙事。后续开发过程中，项目主线已经调整为通用蓝图式仿真框架：

- 水声物理仍是重要应用域，但不再强迫 Core 定义统一物理 payload。
- Bellhop、RAM、Kraken、PE、AI provider 等模型进入 M20+N 插件阶段。
- Source/SL、Propagation/TL、Noise/NL、Receiver/DT、Signal Processing 等通过插件 payload、adapter 和 capability descriptor 表达。
- Core 维护通用可执行图、插件契约、版本治理、可复现运行、报告和 SDK。

## Closed Framework Milestones

以下里程碑按当前框架范围视为已收口：

```text
M00 M01 M02 M03 M04 M05 M06 M07
M08 M09 M10 M11 M12 M13
M15 M16 M17 M18 M19 M20
```

M14 的当前收口方式是“Domain Plugin Boundary / M20+N deferred”：它不是未完成某个具体声场模型 wrapper，而是把具体水声算法从 Core 主线中移出。

## Post-M20 Slices

SDK Toolchain 和 ProcessPool 是 post-M20 基础设施收口，不是 M21：

- SDK 解决插件作者如何声明接口、生成 manifest/schema/stub、打包 `.apkg`、安装注册。
- ProcessPool 解决进程级插件在安全边界内的性能优化。

二者都必须继续服从 Runner、VersionLock、Cache、RunSnapshot、M20 E2E。

## Historical Material Policy

旧文档已经进入压缩归档，只用于追溯“当时为什么这么设计”。它不能直接要求当前代码回到旧路线。

当历史文档与当前代码事实冲突时：

1. 以代码事实为准。
2. 在当前事实源中写明新的设计边界。
3. 如需恢复旧方向，必须先提出新的设计审计和迁移计划。
