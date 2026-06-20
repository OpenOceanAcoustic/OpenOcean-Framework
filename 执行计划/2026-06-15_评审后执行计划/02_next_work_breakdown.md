# 02 下一步工作拆分

## P0 文档与需求冻结

### 目标

冻结 MVP 范围，避免后续 Agent 在不稳定目标上开发。

### 工作项

- 确认 MVP 用户路径。
- 确认首个示例工作流。
- 确认首批模型支持范围。
- 确认高风险模块人工评审人。
- 确认测试覆盖率门禁。

### 验收

- MVP 范围文档确认。
- P1 开发任务可启动。

## P1 C++ Core + Schema + Plugin Manifest

### 对应模块

- M00
- M01
- M02

### 工作项

- 建立 CMake 工程骨架。
- 建立核心类型。
- 建立参数与领域对象。
- 建立 Schema Registry。
- 建立 Plugin Manifest。
- 建立 Manifest 示例。

### 验收

```powershell
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

## P2 Blueprint Graph + Pin Type + Graph Compiler

### 对应模块

- M03
- M04
- M05

### 工作项

- 实现 Graph/Node/Pin/Edge。
- 支持 Data Edge 和 Exec Edge。
- 实现 Pin Type Registry。
- 实现 Graph Compiler。
- 输出 ExecutionPlan。

### 验收

- 能保存和加载一个工作流。
- 能检测非法连线。
- 能编译出 ExecutionPlan。

## P3 DAG Runtime + Cache + RunSnapshot

### 对应模块

- M06
- M10
- M11

### 工作项

- 实现 DAG Executor。
- 实现 TaskState。
- 实现 Cache Fingerprint。
- 实现 RunSnapshot。
- 实现运行事件记录。

### 验收

- 三节点 mock DAG 可运行。
- 第二次运行可缓存命中。
- 每次运行生成 RunSnapshot。

## P4 Plugin SDK 最小闭环

### 对应模块

- M07
- M08
- M09

### 工作项

- 内置节点。
- Command Plugin。
- Python Worker 可选。
- 插件错误契约。

### 验收

- 一个外部 EXE mock 模型可作为节点运行。
- 插件错误能被 Runtime 捕获。

## P5 节点契约解释与声场接入

### 对应模块

- M13
- M14

### 工作项

- 定义 DataProductDescriptor。
- 定义 InputRequirementDescriptor。
- 定义 ConversionRule / AdapterSuggestion。
- 实现 Node Contract Interpreter / Validator。
- Bellhop-like wrapper 后置到 M14，并通过描述器声明输出能力。
- 信号合成链路必须等待解释器能校验 provide/require 后再接入。

### 验收

- Bellhop-like、RAM/Kraken/PE/AI mock 输出可被解释为不同 DataProduct。
- 算法节点输入需求可被校验，能力缺口有结构化诊断。

## P6 CLI/Report/Runner API

### 对应模块

- M15
- M16
- M17

### 工作项

- CLI validate/compile/run/report。
- HTML Report。
- Runner API。

### 验收

- CLI 能运行示例工作流并导出 HTML 报告。

## P7 UI 初版

### 对应模块

- M18

### 工作项

- 节点库。
- 图编辑器。
- 参数面板。
- 运行面板。
- 诊断面板。

### 验收

- 用户可拖节点、连线、填参数、运行 mock workflow。

## P8 热更新与 E2E 回归

### 对应模块

- M19
- M20

### 工作项

- 版本锁定。
- Schema Migration。
- E2E smoke/full。

### 验收

- 插件版本变化触发兼容性判断。
- E2E smoke 在 CI 中通过。
