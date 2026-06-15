# 03 需求与总体框架重审

## 1. 需求层次

原需求文档覆盖了平台级能力，但应拆成四层：

| 层次 | 内容 | 是否 MVP |
| --- | --- | --- |
| 核心仿真闭环 | 参数、模型、信号、输出、报告 | 是 |
| 插件化能力 | SDK、Manifest、C ABI、EXE Adapter | 是 |
| 低代码体验 | Blueprint UI、节点库、诊断 | 是 |
| 平台增强 | 热更新、模型市场、分布式、协作 | 否 |

## 2. 总体框架重排

推荐总体框架：

```text
Project
  contains WorkflowSpec
  contains PluginLock
  contains RunHistory

WorkflowSpec
  contains BlueprintGraph
  references NodeManifest

GraphCompiler
  validates Schema/PinType/Capability
  emits ExecutionPlan

Runtime
  executes ExecutionPlan
  produces RunSnapshot

Report
  reads RunSnapshot
  renders HTML
```

## 3. 需求追踪矩阵

| 需求 | 架构对象 | 模块 |
| --- | --- | --- |
| 低代码搭建仿真 | BlueprintGraph | M03, M18 |
| 参数统一 | ParameterSet, Schema | M01, M02 |
| 插件接入 | PluginManifest, C ABI | M02, M08, M09 |
| 图编译校验 | GraphCompiler | M05 |
| 运行调度 | DagExecutor | M06 |
| 信号级仿真 | Channel/Signal Chain | M13 |
| Bellhop 样例 | Bellhop Wrapper | M14 |
| 结果复现 | RunSnapshot | M11 |
| 缓存 | Fingerprint, CacheStore | M10 |
| HTML 报告 | ReportBuilder | M16 |

## 4. MVP 需求冻结建议

MVP 只冻结以下需求：

1. 支持一个项目包含一个工作流。
2. 支持节点、Pin、连线、参数表单。
3. 支持 Graph Compiler 静态校验。
4. 支持 C++ Runtime 执行。
5. 支持 Command Plugin 或 C++ mock plugin。
6. 支持一个 Bellhop-like 示例。
7. 支持 RunSnapshot 和 HTML 报告。

暂不冻结：

- 多用户协作。
- 插件市场。
- 实时热更新。
- 分布式调度。
- 所有模型格式兼容。

## 5. 框架风险

| 风险 | 影响 | 处理 |
| --- | --- | --- |
| 框架过早泛化 | 迟迟跑不通 MVP | 以 Bellhop-like 闭环约束设计 |
| 参数模型过大 | 难维护 | 标准核心 + 扩展字段 |
| UI 先行 | 后端契约不稳导致返工 | 先 Schema/Compiler |
| 插件 ABI 不稳 | 第三方无法接入 | 早期冻结最小 ABI |

## 6. 结论

需求方向正确，但需要用 MVP 闭环约束范围。总体框架应从“平台能力罗列”转为“从 WorkflowSpec 到 RunSnapshot 的确定性链路”。
