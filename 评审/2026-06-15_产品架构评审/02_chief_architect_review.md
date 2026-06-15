# 02 架构设计总工程师视角重审

## 1. 总体架构判断

当前架构方向是合理的：用户层采用 UE5 Blueprint 风格，执行层采用可编译的 DAG/Task Runtime，核心基础设施采用 C++ First，插件通过 SDK、C ABI、EXE Adapter 和 Python Worker 接入。

核心判断：

```text
Blueprint Graph 是用户表达模型
ExecutionPlan 是工程执行模型
DAG Runtime 是调度模型
Plugin SDK 是生态边界
Schema/PinType 是稳定契约
RunSnapshot 是审计与复现边界
```

只要这几个边界守住，系统可以逐步扩展；如果边界混乱，后期会变成不可维护的脚本平台。

## 2. 架构分层重审

建议最终分层：

```text
UI Layer
  Blueprint Editor / Inspector / Run Panel / Report Viewer

Application Layer
  Runner API / CLI / Project Manager

Compiler Layer
  Blueprint Graph -> ExecutionPlan

Runtime Layer
  DAG Executor / Scheduler / Control Flow / Cache / Provenance

Plugin Layer
  C++ Plugin / C ABI / Command Plugin / Python Worker

Domain Layer
  Acoustics Types / Signal Types / Parameter Schema / Unit System

Infrastructure Layer
  Error / Memory / Thread / Resource / Logging / Diagnostics
```

## 3. 关键架构决策

### 3.1 C++ First 是必要的

原因：

- 声场模型和信号算法涉及大规模数组。
- 插件 ABI 稳定性要求高。
- Runtime、缓存、调度、资源管理不应依赖 Python。
- Python 包冲突问题客观存在。

但 C++ First 不代表所有算法都必须 C++。Python 应作为 Worker 模式隔离运行。

### 3.2 C ABI 只能作为稳定边界，不作为高级 SDK

C ABI 适合跨编译器、跨语言、跨动态库边界。高级 SDK 可以用 C++ wrapper，但稳定契约应落在 C ABI 或 Manifest/Schema 上。

### 3.3 参数统一不能依赖单一巨型结构

正确策略：

```text
标准核心参数
  + 领域对象
  + ParameterSet 扩展字段
  + 插件 Adapter 映射
  + Schema 校验
```

错误策略：

```text
一个试图覆盖所有模型的 OceanSimulationMegaParams
```

## 4. 基础设施重审

基础设施文档已经覆盖对象池、线程池、内存池、资源管理、日志诊断和缓存。总工程师视角下，还需要强调：

- 基础设施不能依赖声学模型。
- 基础设施不能依赖 UI。
- Runtime 可以依赖基础设施，基础设施不能反向依赖 Runtime。
- 内存池和对象池必须有 Debug 检查。
- ThreadPool 必须区分 CPU task 和 IO wait。
- ResourceManager 必须处理失败保留和成功清理。

## 5. SDK 设计重审

SDK 应分层：

```text
Stable ABI
  C ABI structs/functions

Native SDK
  C++ wrapper, RAII, typed helpers

Command SDK
  JSON manifest + file/stdin/stdout protocol

Python SDK
  Worker protocol + Python helper package
```

首期必须先稳定：

- Plugin Manifest。
- Node Manifest。
- Pin Type。
- Parameter Schema。
- Execute Contract。
- Error Contract。

暂缓：

- 完整插件市场。
- 复杂热更新。
- 多语言高级 SDK 自动生成。

## 6. 模块设计重审

M0-M20 拆分方向正确，但需要严格控制依赖顺序：

```text
M00-M05 决定系统形状
M06-M11 决定运行可信度
M12-M14 决定领域能力
M15-M18 决定用户入口
M19-M20 决定长期演化
```

最危险的模块：

- M02 Schema/Manifest。
- M04 Pin Type。
- M05 Graph Compiler。
- M06 Runtime。
- M10 Cache Fingerprint。
- M11 RunSnapshot。
- M19 Hot Reload。

这些模块必须由人工评审，不建议完全交给 Agent 自主合并。

## 7. AI Agent 拆分重审

AI Agent 拆分必须增加四个约束：

1. 禁止修改范围。
2. 上游依赖检查。
3. 验收证据。
4. 风险回滚说明。

每个 Agent 任务应固定格式：

```text
任务目标
输入文档
允许修改文件
禁止修改文件
必须新增测试
验收命令
人工评审点
失败回滚策略
```

## 8. 总工程师结论

OpenOcean 架构可以成立，但必须先冻结最小核心契约。当前最优路径不是先做完整 UI，而是先完成：

```text
Core Types
Schema/Manifest
Blueprint Graph
Pin Type
Graph Compiler
DAG Runtime
RunSnapshot
Plugin ABI
```

这些完成后，再接真实声场模型、信号链路和低代码 UI。
