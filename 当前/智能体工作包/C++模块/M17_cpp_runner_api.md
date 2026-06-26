# M17 C++ Runner API

## 1. 模块目标

为 UI、CLI、测试和外部系统提供统一 Runner API。

本模块是 C++ First 架构的一部分，输出必须能够被后续 Agent、人工开发者、评审者和测试系统直接消费。文档中的类名、文件路径和验收标准应作为实现时的默认约束；如果代码库已有更成熟的局部约定，应在不破坏模块边界的前提下沿用。

## 2. 上游依赖

M05, M06, M11, M15

Agent 开工前必须确认上游模块的公开头文件、测试夹具或 mock 已存在。如果上游尚未实现，可以先建立最小 mock，但 mock 必须位于测试或示例区域，不能污染正式 API。

## 3. 模块边界

### 3.1 本模块负责

Runner API 不暴露 Runtime 私有实现；异步运行必须可取消、可订阅、可查询。

### 3.2 本模块不负责

- 不实现与当前模块无关的 UI 细节。
- 不引入跨模块的大型重构。
- 不把临时测试代码放入公共头文件。
- 不绕过 Schema、类型系统、运行时或错误模型中的既定边界。

## 4. 建议文件拆分

- cpp/include/openocean/api/*.hpp
- cpp/src/api/*.cpp
- cpp/tests/api/*.cpp

文件命名可以根据现有工程风格调整，但必须保持 include、src、tests 三类职责清晰。公共 API 放入 cpp/include/openocean，内部实现放入 cpp/src，测试放入 cpp/tests。

## 5. 关键类拆分

- api::Runner
- api::RunnerOptions
- api::RunHandle
- api::RunStatus
- api::RunEvent
- api::RunResult
- api::GraphService
- api::PluginService

每个公开类都需要明确：所有权、线程安全、异常策略、序列化策略、与插件 ABI 的关系。若类会被插件使用，必须避免暴露 STL ABI 不稳定细节到 C ABI 边界。

## 6. 数据契约与接口约束

Runner API 不暴露 Runtime 私有实现；异步运行必须可取消、可订阅、可查询。

接口输入必须具备可校验性。对于参数、Schema、Pin、ExecutionPlan、RunSnapshot 等核心对象，必须提供 round-trip 测试，保证保存后再加载不会丢失语义。

## 7. 实现步骤

1. 定义 Runner
1. 实现 validate
1. 实现 compile
1. 实现 run sync
1. 实现 run async
1. 实现 event subscription
1. 实现 cancel
1. 实现 result query

实现时建议每完成一个步骤就补一个最小测试。不要等全部实现完成后再一次性补测试，因为该项目模块依赖深，后补测试很容易漏掉失败路径。

## 8. 失败模式

- 输入缺失或字段类型不匹配。
- 上游模块未实现或 mock 行为与真实接口不一致。
- 序列化 round-trip 后语义变化。
- 资源释放、取消、异常路径没有覆盖。
- 插件版本、Schema 版本或缓存指纹没有进入审计记录。

## 9. 测试矩阵

- 同步运行
- 异步运行
- 取消
- 事件顺序
- 失败结果
- 多运行隔离

测试命名建议使用 	est_<module>_<behavior> 形式。核心模块必须覆盖成功路径、失败路径、边界输入、空输入、重复调用和序列化场景。

## 10. 覆盖率要求

- 核心类和纯逻辑函数目标覆盖率：95%。
- 与外部进程、Python、UI、文件系统强相关的模块允许用 mock 和集成测试补足。
- 每个模块必须至少包含一个 smoke test。
- 任何影响 ABI、Schema、缓存、RunSnapshot 的变更必须包含回归测试。

## 11. 验收标准

- CLI 和 UI 都通过 Runner API 调用核心能力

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

API 过早稳定会限制内部演化，需版本化。

评审时应优先看失败路径、所有权、线程安全、版本兼容、测试覆盖和跨模块耦合。任何为了快速通过测试而破坏公共接口边界的实现都应退回。

## 14. 2026-06-17 被动声纳方程契约补充

Runner API 必须同时支持模块单独调用和完整工作流调用。

建议暴露的服务能力：

- `validateContract`：校验 Schema、Manifest、DomainRole、Capability。
- `inspectCapabilities`：查询节点能力和物理假设。
- `validateWorkflow`：校验声纳方程链路和 PinType。
- `compileWorkflow`：输出 ExecutionPlan。
- `runWorkflow`：运行完整工作流。
- `runNode`：单独运行 Source、Environment、Propagation、Synthesis、Processing 等模块。
- `subscribeResultStream`：订阅实时结果流。
- `cancelRun`：取消长任务、实时流或反演循环。

API 不应要求调用方理解 Runtime 私有结构；UI、CLI、SDK 都应通过同一组契约对象交互。

## 15. 2026-06-26 实施结果

M17 Runner API 已在 `E:\phD_sysu\Framework\OpenOcean-Framework` 完成当前最小产品入口切片。

已完成：

- 新增 `openocean::api::Runner`。
- 新增 `RunnerRequest`、`RunnerResult`、`RunnerStage`、`RunnerStatus`。
- `Runner::compile()` 封装 `GraphCompiler`。
- `Runner::run()` 封装 compile、`RunContext`、`DAGExecutor`、`FileCacheStore`、`RunSnapshot`。
- request validation、compile failure、runtime failure、snapshot failure 分阶段返回。
- Runner 支持 M16 edge mapping 经产品入口完整执行。
- cache root 开启后可跨 Runner run 复用 Runtime cache。
- event sink 异常由 RunContext 隔离，不击穿 Runner。

验收结果：

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_runner_api|test_graph_compiler|test_execution_plan_runtime" --output-on-failure
ctest --preset gcc-debug --output-on-failure
git diff --check
```

当前结果：

- M17 定向回归通过。
- 全量 CTest 47/47 通过。
- 代码仓库 `OpenOcean-Framework/main` 已推送到 GitHub，最新提交为 `dde6ce7 M17 feat: add product runner API`。

后续约束：

- M18 CLI 必须调用 Runner API，不私造 `GraphCompiler + DAGExecutor + RunContext`。
- 报告读取必须以 RunSnapshot 为事实源，不读临时日志。
