# M06 C++ DAG Runtime

## 1. 模块目标

实现 C++ DAG/Task Runtime，负责并行调度、任务状态、取消、失败传播和缓存命中。

本模块是 C++ First 架构的一部分，输出必须能够被后续 Agent、人工开发者、评审者和测试系统直接消费。文档中的类名、文件路径和验收标准应作为实现时的默认约束；如果代码库已有更成熟的局部约定，应在不破坏模块边界的前提下沿用。

## 2. 上游依赖

M05, M10, M11

Agent 开工前必须确认上游模块的公开头文件、测试夹具或 mock 已存在。如果上游尚未实现，可以先建立最小 mock，但 mock 必须位于测试或示例区域，不能污染正式 API。

## 3. 模块边界

### 3.1 本模块负责

Runtime 只执行 ExecutionPlan；任务输入输出必须通过 RunContext 管理；所有任务事件必须写入 provenance。

### 3.2 本模块不负责

- 不实现与当前模块无关的 UI 细节。
- 不引入跨模块的大型重构。
- 不把临时测试代码放入公共头文件。
- 不绕过 Schema、类型系统、运行时或错误模型中的既定边界。

## 4. 建议文件拆分

- cpp/include/openocean/runtime/*.hpp
- cpp/src/runtime/*.cpp
- cpp/tests/runtime/*.cpp

文件命名可以根据现有工程风格调整，但必须保持 include、src、tests 三类职责清晰。公共 API 放入 cpp/include/openocean，内部实现放入 cpp/src，测试放入 cpp/tests。

## 5. 关键类拆分

- runtime::DagExecutor
- runtime::Task
- runtime::TaskId
- runtime::TaskState
- runtime::Scheduler
- runtime::RunContext
- runtime::ExecutionEvent
- runtime::CancellationToken
- runtime::TaskResult

每个公开类都需要明确：所有权、线程安全、异常策略、序列化策略、与插件 ABI 的关系。若类会被插件使用，必须避免暴露 STL ABI 不稳定细节到 C ABI 边界。

## 6. 数据契约与接口约束

Runtime 只执行 ExecutionPlan；任务输入输出必须通过 RunContext 管理；所有任务事件必须写入 provenance。

接口输入必须具备可校验性。对于参数、Schema、Pin、ExecutionPlan、RunSnapshot 等核心对象，必须提供 round-trip 测试，保证保存后再加载不会丢失语义。

## 7. 实现步骤

1. 实现 TaskState
1. 实现依赖计数调度
1. 接入 ThreadPool
1. 接入取消令牌
1. 接入缓存检查
1. 接入事件流
1. 实现失败传播

实现时建议每完成一个步骤就补一个最小测试。不要等全部实现完成后再一次性补测试，因为该项目模块依赖深，后补测试很容易漏掉失败路径。

## 8. 失败模式

- 输入缺失或字段类型不匹配。
- 上游模块未实现或 mock 行为与真实接口不一致。
- 序列化 round-trip 后语义变化。
- 资源释放、取消、异常路径没有覆盖。
- 插件版本、Schema 版本或缓存指纹没有进入审计记录。

## 9. 测试矩阵

- 三节点 DAG
- 并行分支
- 上游失败
- 用户取消
- 缓存跳过
- 事件顺序
- 多次运行隔离

测试命名建议使用 	est_<module>_<behavior> 形式。核心模块必须覆盖成功路径、失败路径、边界输入、空输入、重复调用和序列化场景。

## 10. 覆盖率要求

- 核心类和纯逻辑函数目标覆盖率：95%。
- 与外部进程、Python、UI、文件系统强相关的模块允许用 mock 和集成测试补足。
- 每个模块必须至少包含一个 smoke test。
- 任何影响 ABI、Schema、缓存、RunSnapshot 的变更必须包含回归测试。

## 11. 验收标准

- 最小工作流可执行；UI/CLI 能订阅进度；失败可定位

验收时需要同时检查代码、测试、示例和文档。若模块只实现了 happy path，不视为完成。

## 12. Agent 交付物

- 新增或修改的头文件。
- 新增或修改的源文件。
- 单元测试文件。
- 必要的 mock、testdata 或 example。
- 更新后的 CMake target。
- 更新后的文档或 README。
- 验收命令输出摘要。

## 13. 风险与评审关注点

并发 bug 难复现，必须有确定性测试模式。

评审时应优先看失败路径、所有权、线程安全、版本兼容、测试覆盖和跨模块耦合。任何为了快速通过测试而破坏公共接口边界的实现都应退回。

## 14. 2026-06-17 被动声纳方程契约补充

Runtime 必须支持水声仿真的三类时间语义：

- offline clock：离线文件和批处理。
- realtime clock：TCP/UDP 或实时仿真输入。
- replay clock：历史数据回放和可复现实验。

Runtime 还必须支持声场模型长任务、海底/环境反演循环、参数扫描和寻优、可取消运行、局部缓存命中，以及运行进度、当前迭代、停止原因事件上报。

任何实时流节点都必须声明 backpressure、frame drop policy、buffer limit 和超时策略。
