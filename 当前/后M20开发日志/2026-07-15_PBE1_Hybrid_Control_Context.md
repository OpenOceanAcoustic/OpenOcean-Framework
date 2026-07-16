# 2026-07-15 PBE-1 Hybrid Control Context

状态：Functional gates passed; certification pending

## 本轮目标

将现有 Dataflow DAG 与 Framework-owned exec token 合并为双模式运行底座，补齐可由 Studio 编写、Compiler 验证、Runner 执行、Checkpoint 精确恢复的正式控制流。

## 实施前代码事实

- Graph 已支持 data/exec/event edge。
- Core 已有 If/ForEach/While/SubWorkflow 原型。
- 产品运行仍通过 `ControlRuntimeOptions` 注入条件、循环体和子计划。
- RunContext 数据地址目前以 node/pin/schema/type 为主，不能稳定隔离并发 CallFrame 和循环迭代。
- Studio 尚不能表达完整 token flow。

## 实施顺序

1. ContextAddress、ActivationContext 和事务数据存储。
2. NodeActivationEngine 共用执行入口。
3. ExecutionPlan v4 与严格 ControlFlowGraph 编译。
4. HybridTokenExecutor 与 Flow 节点。
5. Checkpoint、Snapshot、Trace、Debugger、Cache 收口。
6. SDK/APKG activation metadata。
7. Engine、AppHost、FastAPI、Studio 接入。
8. OOB dataflow 回归与混合控制流 E2E。

## 边界

- 插件只能输出控制数据，不能发出 token 或控制 Graph 跳转。
- 插件内部循环保持原子；需要精确恢复时拆成 step plugin。
- 不引入隐式全局变量、任意 goto、隐式并行循环或水声固定流程。
- RunSnapshot 仍是持久事实，Trace 只提供诊断证据。

## 基线

2026-07-15 执行：C++ 93/93、Python 27 passed/1 skipped、UI 34/34、UI production build 通过。

## 2026-07-15 收口事实

- 双模式已经落地：旧图显式迁移为 `dataflow`，控制图显式选择 `hybrid_token`。
- 层级上下文和 activation 事务已经进入 Runtime；失败 activation 不发布部分数据。
- ExecutionPlan v4 编译器拒绝任意 exec 环、无界循环、越界 Continue/Break、循环体断头路、非法 pure-data 节点和不可达动作。
- Hybrid Runtime 支持惰性纯数据依赖、确定性 Sequence、Branch、ForEach、While、Phi、Return、失败出口和精确暂停恢复。
- Snapshot、Trace、cache 和 checkpoint 已记录 execution model、context schema、控制事实和循环状态。
- SDK/APKG、Engine、AppHost、FastAPI、Studio 已完成 activation metadata、Flow 模板、exec socket 和高层 mutation API 接入。
- 产品路径中的 `ControlRuntimeOptions` 旁路已删除；进程插件仅接收 Stable ABI data payload。
- FastAPI 真实安装进程插件的 Hybrid E2E 已通过；旧 dataflow、AppHost、APKG certification 回归已通过。

验证结果：

```text
C++ CTest        97/97 passed
Python pytest    29 passed, 1 skipped
UI Vitest        36/36 passed
UI Playwright    4/4 passed
UI build         passed
git diff --check passed
```

未执行 LCOV、ASAN、UBSAN、100 次重放和真实 OOB Hybrid 浏览器认证，因此本日志不标记为 Production Certified。
