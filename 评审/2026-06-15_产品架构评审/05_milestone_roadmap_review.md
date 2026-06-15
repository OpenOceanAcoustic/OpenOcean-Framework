# 05 里程碑节点重审

## 1. 原里程碑问题

原里程碑覆盖完整，但存在三个问题：

1. 并行推进面过大。
2. UI、SDK、Runtime、模型接入的依赖关系需要更明确。
3. 每个阶段缺少产品可演示成果。

## 2. 重排后的里程碑

### P0 文档归档与需求冻结

目标：

- 完成文档归档。
- 冻结 MVP 需求。
- 明确模块边界。

产出：

- 本重审目录。
- 需求追踪矩阵。
- 决策清单。

### P1 C++ Core 与 Schema

目标：

- 建立核心类型。
- 建立 Schema。
- 建立 Plugin Manifest。

对应模块：

- M00
- M01
- M02

### P2 Blueprint Graph 与 Compiler

目标：

- 建立蓝图图模型。
- 建立 Pin 类型系统。
- 建立 Graph Compiler。

对应模块：

- M03
- M04
- M05

### P3 Runtime 与可信运行

目标：

- DAG Runtime。
- Cache Fingerprint。
- Provenance RunSnapshot。

对应模块：

- M06
- M10
- M11

### P4 插件最小闭环

目标：

- 内置节点。
- Command Runtime。
- Python Worker 可选。
- 最小 SDK。

对应模块：

- M07
- M08
- M09

### P5 声场与信号链路

目标：

- Channel/Signal Chain。
- Bellhop Wrapper。
- 信号合成示例。

对应模块：

- M13
- M14

### P6 用户入口

目标：

- CLI。
- HTML Report。
- Runner API。
- UI 初版。

对应模块：

- M15
- M16
- M17
- M18

### P7 长期演化

目标：

- 热更新。
- 版本治理。
- E2E 回归。

对应模块：

- M19
- M20

## 3. 每阶段演示物

| 阶段 | 演示物 |
| --- | --- |
| P1 | 加载插件 Manifest 并校验参数 |
| P2 | 保存蓝图并编译出 ExecutionPlan |
| P3 | 执行 mock DAG 并生成 RunSnapshot |
| P4 | 外部 EXE 插件作为节点运行 |
| P5 | Bellhop-like 模型输出进入信号链路 |
| P6 | CLI 运行工作流并导出 HTML 报告 |
| P7 | 插件版本变化触发迁移/缓存失效 |

## 4. 决策门

| 决策门 | 条件 |
| --- | --- |
| D1 进入 Runtime | Schema、Graph、PinType、Compiler 通过测试 |
| D2 接真实模型 | Command Runtime 和 RunSnapshot 可用 |
| D3 做 UI | Runner API 和诊断格式稳定 |
| D4 做热更新 | Plugin 版本锁定和缓存指纹稳定 |

## 5. 结论

里程碑必须按风险排序，而不是按功能吸引力排序。先稳契约，再稳运行，再接模型，再做体验。
