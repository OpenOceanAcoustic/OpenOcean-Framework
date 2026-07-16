# 2026-07-16 PBE-1 卡片控制出口与全局失败路由

## 状态

Functionally Verified

## 决策

- 每个 `exec_action` 插件节点具有 `In/Done/Failed` 基础控制端口。
- 未连接 Failed 自动进入 Framework-owned Graph Failed。
- 默认路由不生成隐藏节点或隐藏边，但必须在 Studio 卡片上可见。
- 显式 Failed 恢复成功后使用 `completed_with_recovery`。
- 插件进程不接收控制 token，控制流继续由 Core 调度。

## 实施顺序

1. Graph policy 与 exec outcome contracts。
2. ExecutionPlan v5 与严格编译器。
3. Hybrid Runtime、Checkpoint、Snapshot、Trace、Report。
4. SDK、PackageSpec、APKG Validator 与 Template Catalog。
5. AppHost、FastAPI、Studio 与 OOB E2E。

## 验收口径

本日志只有在 C++、Python、UI 和真实浏览器链路全部通过后，才能更新为 Verified。

## 实施结果

- `BlueprintDocument` 已固化 `graph_failed` 控制策略，旧文档缺省迁移为该策略。
- ExecutionPlan v5 已显式编译 `explicit_successor`、`graph_failed` 与 `activation_complete`。
- Hybrid Runtime 不再把已恢复的失败节点改记成功；最终结果使用 `completed_with_recovery`。
- RunSnapshot v4、Trace、Checkpoint、HTML Report 与 AppHost 事件均记录 outcome route 和 `failure_handled`。
- SDK、PackageSpec、APKG Validator、模板目录和 Studio 共享同一份 exec outcome metadata。
- Studio 卡片可见显示默认失败路由，并区分未处理失败与已恢复失败。
- Studio 作者态请求增加串行队列，避免“创建会话、切换模式、拖入 Flow 节点”并发覆盖 BlueprintDocument。

## 验收证据

- `cmake --build --preset gcc-debug`：通过。
- `ctest --preset gcc-debug --output-on-failure`：97/97 通过。
- `python -m pytest py/tests -q`：31 passed，1 skipped。
- `npm --prefix ui run test`：51/51 通过。
- `npm --prefix ui run build`：通过。
- 基础 Playwright：4/4 通过。
- 真实浏览器验收：4/4 通过，包括 Flow 全节点可视化编排、Composite OOB、OOB Dataflow 和 OOB Hybrid。
- OOB Hybrid 同一场景已验证：正常 SHD、Branch 跳过、未连接 Failed 的 Graph Failed、显式 Failed 恢复后的 `completed_with_recovery`。

## 未认证项

本切片未执行 LCOV/branch coverage、ASAN/UBSAN、MSVC 矩阵和长时 soak；这些仍属于 PBE-09 发行认证门禁，不影响本切片的功能闭环结论。
