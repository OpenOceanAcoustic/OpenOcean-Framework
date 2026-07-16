# PBE-04/05 层级上下文与混合控制流设计

日期：2026-07-15  
状态：功能实现已验证；覆盖率与发行认证待 PBE-09

## 1. 目的

本切片保留现有 Dataflow DAG，同时为同一 BlueprintDocument 增加正式的执行令牌控制平面：

```text
Workflow / BlueprintDocument
  -> Data plane: payload, artifact, mapping, adapter
  -> Exec plane: entry, sequence, branch, loop, return, failure
  -> ExecutionPlan v4
  -> DAGExecutor or HybridTokenExecutor
  -> NodeActivationEngine
  -> RunSnapshot / Trace / Checkpoint
```

旧 OOB Compute -> SHD Writer 图继续使用 `dataflow` 模式。混合图必须显式声明
`hybrid_token`，不能通过添加一条 exec edge 暗中改变运行语义。

## 2. 不可变边界

- 插件可以在自身进程内部执行条件和循环，但该过程对 Framework 是原子黑盒。
- 插件只能输出 bool、enum、items、state digest 或 ArtifactDescriptor，不能产生 ExecutionToken、指定下一节点或持有 Graph 句柄。
- 需要断点、单步、精确恢复和审计的迭代必须由 Framework Flow 节点控制。
- RunContext 只拥有 run 级基础设施；调用帧、事件、分支、迭代和节点激活使用显式层级上下文。
- 所有 activation 输出先暂存，成功后原子发布；失败、取消或异常全部回滚。
- Core 不定义水声物理 payload，不把领域条件转换为隐式控制规则。

## 3. 执行模型

`GraphExecutionModel` 取值为 `dataflow` 或 `hybrid_token`。

`NodeActivationMode` 取值为：

- `exec_action`：收到执行令牌后执行。默认用于进程插件和有副作用节点。
- `pure_data`：无副作用且确定，可在动作节点物化输入时惰性求值。

混合模式只执行被 token 到达的动作节点。动作节点所需的纯数据依赖按需求值，未选择分支的数据闭包不得执行。token 排序固定为
`(simulation_time_ns, priority, sequence)`。

## 4. 层级上下文

逻辑地址采用稳定的 typed segments：

```text
root / event / call / branch / iteration / activation
```

`ContextAddress` 进入 state、checkpoint、snapshot 和 provenance；run-specific
`ActivationId` 只进入 Trace、worker request 和实时事件。运行数据键为：

```text
(context_address, node_id, pin_id, schema_id, type_id)
```

不同 CallFrame、循环迭代和并发事件不能通过相同 node id 读写彼此数据。

## 5. 控制节点

Framework 提供 `Flow.Entry/Branch/Sequence/ForEach/While/Continue/Break/Phi/Return`。

- Branch 使用 bool 条件，输出 Then/Else。
- ForEach 串行遍历 items，输出当前 item/index。
- While 在每个循环头重新求值纯条件。
- 循环体每条路径必须终止于 Continue、Break、Return 或失败。
- 循环必须同时具有最大迭代次数和最大持续时间。
- 分支数据使用显式 Phi 合并；跨迭代数据使用 PBE-05 StateCell 或 artifact。
- 节点失败默认终止 run；只有节点实例显式配置 failure routing 时才产生 Framework-owned Failed token。

## 6. 编译与运行

GraphCompiler 分别构建 DataDependencyGraph 和 ControlFlowGraph，再生成同一个
ExecutionPlan v4。数据平面保持无环；exec 环只允许已识别的 Continue -> Loop 回边。

共享 NodeActivationEngine 负责输入物化、adapter、cache、executor 调用、事务输出和
provenance。DAGExecutor、HybridTokenExecutor、SimulationRuntime 和
BlueprintLanguageRuntime 均复用该入口，不建立第二套插件执行路径。

现有 `ControlRuntimeOptions` 运行时注入分支计划、循环体和谓词的路径在迁移测试后删除。

## 7. 暂停、恢复与缓存

ExecutionCheckpoint 记录待执行 token、continuation stack、循环帧、CallFrame、事件游标、
已提交状态摘要、ArtifactDescriptor、Blueprint/Plan/VersionLock/context schema digest。

暂停边界固定为节点前后、分支选择后、迭代边界、事件边界和 callable 边界。进程插件执行期间不强制暂停，worker 返回后再生效。

ActivationId 不进入 cache key。循环 item/index 和条件值必须作为显式输入参与摘要。
`exec_action` 默认不缓存，只有显式声明 deterministic、side-effect-free、cacheable 后才允许缓存。

## 8. Studio 语义

- 同一画布同时显示数据 socket 和 exec socket。
- Flow 节点位于独立“流程”分类，不进入已安装插件列表。
- APKG 卡片的 exec socket 由后端根据 activation mode 生成。
- ForEach/While 明确显示 Body、Continue、Break、Completed。
- 前端只提交高层 graph mutation；Compiler 是最终事实权威。

## 9. 收口标准

- 旧 OOB dataflow 图无行为变化。
- Branch 只执行选中分支，未选纯数据闭包不执行。
- ForEach/While 的顺序、Break/Continue 和恢复点确定。
- activation 失败不发布部分数据，不泄漏 artifact lease。
- checkpoint 不兼容时结构化拒绝，不能猜测式恢复。
- 相同输入运行 100 次具有相同 token 顺序、分支、迭代和输出摘要。
- C++、FastAPI、UI、浏览器 E2E 全部通过；新增代码 line coverage >=95%，branch coverage >=90%。

## 10. 2026-07-15 实现事实

- 已实现 `ContextAddress`、`ActivationId`、事务式 `ActivationContext` 和按上下文寻址的数据存储。
- 已实现 ExecutionPlan v4、严格 Hybrid 编译/校验、`HybridTokenExecutor` 和共享 `NodeActivationEngine`。
- 已实现 Entry、Branch、Sequence、ForEach、While、Continue、Break、Phi、Return 及显式失败出口。
- 已实现 token 队列、循环帧、上下文数据的精确 checkpoint；损坏或摘要不匹配时拒绝恢复。
- 已删除产品路径中的 `ControlRuntimeOptions`、临时谓词和子计划注入旁路。
- SDK/APKG 已声明 `exec_action/pure_data`；exec socket 只在显式 Hybrid 图中参与验证和展示。
- 进程 worker 和命令插件只读取 data pin；exec token 永不进入 Stable ABI payload。
- Engine、AppHost、FastAPI 和 Studio 已提供执行模式、Flow 节点和 exec 连线的高层操作。
- 固定 Branch/While/ForEach 输入由 BlueprintDocument 在 Runner 边界投影到 Framework 控制 pin。
- Dataflow 图不校验 exec socket，现有插件 DAG 行为保持兼容。

功能验收结果：C++ `97/97`、Python `29 passed / 1 skipped`、UI `36/36`、Playwright `4/4`，UI production build 通过。FastAPI 已跑通“安装进程插件 -> Entry -> 插件动作 -> Branch -> 选中 Return”链路，并确认未选分支标记为 `skipped_by_control`。

尚未声明完成的发行门禁：LCOV 95%/90%、ASAN、UBSAN、100 次确定性重放、真实 OOB Hybrid 浏览器场景。它们属于认证欠项，不影响本切片的功能实现结论。
