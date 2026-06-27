# OpenOcean Framework Docs

本仓库是 OpenOcean Framework 的文档事实源。2026-06-27 已完成一次口径重建：旧评审、旧执行计划、旧网页和旧 M00-M20 工作包已经压缩归档；当前任务应优先读取本页、AGENTS.md、当前/ 和当前 HTML。

## 当前阅读顺序

1. AGENTS.md：长期思想钢印和 agent 执行约束。
2. 当前/FRAMEWORK_CANONICAL_DESIGN.md：当前框架主线。
3. 当前/CURRENT_M00_M20_ROADMAP.md：M00-M20 代码事实与状态。
4. 当前/智能体工作包/C++模块/README.md：C++ 模块入口和每个模块的工作包。
5. 当前/SDK_AND_PLUGIN_INFRASTRUCTURE.md：SDK、plugin builder、apkg、installer。
6. 当前/PROCESS_PLUGIN_RUNTIME.md：Command/Python/Process Pool 进程级插件边界。
7. 当前/M20_PLUS_N_ACOUSTIC_DOMAIN_BACKLOG.md：水声核心算法后开发 backlog。
8. 网页/current_framework_overview.html：给人类快速预览的页面。

## 目录职责

| 路径 | 作用 |
| --- | --- |
| 当前/ | 当前有效 Markdown 事实源。 |
| 当前/智能体工作包/C++模块/ | M00-M20 当前 C++ 工作包。 |
| 网页/ | 当前人类预览 HTML。 |
| 归档/2026-06-27_历史文档压缩归档/ | 旧文档压缩包和 manifest。 |
| index.html | 当前 HTML 入口页。 |

## 归档规则

归档中的文件只作为历史证据。除非用户明确要求追溯历史，否则 agent 不能把归档文件作为当前需求、当前路线图或当前验收标准。若归档内容与当前/ 或 AGENTS.md 冲突，以当前/ 和 AGENTS.md 为准。

## 当前主线

OpenOcean 当前是通用 UE5 Blueprint-like 仿真框架，不是直接在 M00-M20 内冻结水声物理契约。水声 SL/TL/NL/Receiver/Signal Processing 等核心算法进入 M20+N，通过插件、payload schema、adapter、capability descriptor 和 SDK 接入。
