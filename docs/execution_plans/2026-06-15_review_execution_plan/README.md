# OpenOcean 2026-06-15 重审后执行方案

日期：2026-06-15  
时区：Asia/Shanghai  
来源文档：`docs/2026-06-15_product_architecture_review/`

## 1. 执行方案目标

本执行方案把 2026-06-15 的产品经理视角与架构设计总工程师视角重审结果，转化为后续可执行工作。

本目录面向：

- 项目负责人。
- 架构评审人。
- AI Agent。
- 后续模块开发者。

## 2. 重审结论摘要

OpenOcean 的方向成立：

```text
UE5 Blueprint 风格低代码工作流
  + C++ First 基础设施
  + 插件化声场/信号算法
  + Schema/PinType/Manifest 契约
  + DAG Runtime 执行
  + RunSnapshot 可复现审计
```

但下一步必须收敛，不应同时推进所有宏大能力。

优先级应从“平台愿景”转为“可复现仿真最小闭环”。

## 3. 当前关键判断

| 编号 | 判断 | 执行动作 |
| --- | --- | --- |
| J01 | C++ First 是正确方向 | 优先实现 Core、Schema、Compiler、Runtime |
| J02 | Blueprint 是用户表达层，不是执行层 | 保持 Graph 与 ExecutionPlan 分离 |
| J03 | 参数统一不能做巨型结构 | 采用标准核心 + ParameterSet 扩展 + Adapter 映射 |
| J04 | SDK 成败取决于最小稳定契约 | 先冻结 Manifest、Schema、PinType、Error Contract |
| J05 | 热更新不进 MVP | 先做版本锁定和重启式更新 |
| J06 | AI Agent 可开发模块，但高风险模块需人工评审 | M02/M04/M05/M06/M10/M11/M19 必须人工评审 |

## 4. 下一步执行路线

```text
P0 文档与需求冻结
P1 C++ Core + Schema + Plugin Manifest
P2 Blueprint Graph + Pin Type + Graph Compiler
P3 DAG Runtime + Cache + RunSnapshot
P4 Plugin SDK 最小闭环
P5 Bellhop-like 声场样例 + 信号链路
P6 CLI/Report/Runner API
P7 UI 初版
P8 热更新与 E2E 回归
```

## 5. 本目录文件

| 文件 | 用途 |
| --- | --- |
| `README.md` | 执行方案总览 |
| `01_review_result_summary.md` | 重审结果摘要 |
| `02_next_work_breakdown.md` | 下一步工作拆分 |
| `03_agent_execution_queue.md` | AI Agent 可执行任务队列 |
| `04_review_gates.md` | 人工评审门禁 |
| `05_risk_register.md` | 风险清单与缓解 |
| `index.html` | HTML 阅读入口 |

## 6. 第一批推荐执行任务

第一批不建议做 UI，也不建议接多个真实模型。建议先做：

1. M00 项目骨架与质量门禁。
2. M01 C++ Core Datatypes。
3. M02 Schema And Plugin Manifest。
4. M03 Blueprint Graph。
5. M04 Pin Type System。
6. M05 Graph Compiler。

完成后再进入 Runtime。
