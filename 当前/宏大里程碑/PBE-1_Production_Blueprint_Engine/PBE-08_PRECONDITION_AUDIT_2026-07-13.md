# PBE-08 前置条件代码事实审计

Date: 2026-07-13
Scope: PBE-06 Debugger、PBE-07 Plugin Certification、PBE-08 可启动边界
Status: Open findings

## 审计结论

PBE-08 可以继续实现与调试器无关的基础切片，例如作者态/执行态摘要分离、
项目工作区骨架和只读 Trace 查询；但不能宣称 PBE-06、PBE-07 已收口，也不能
开始依赖尚未验证的完整调试与插件认证 UI。

代码提交或公共 API 的存在不等于阶段验收完成。PBE-06 当前属于“核心控制器可用，
产品链路和若干语义仍需修复”；PBE-07 当前属于“基础 profile 可用，fault/full
正在实现且尚未冻结”。

## PBE-06 逐项审计

| 设计要求 | 代码事实 | 审计状态 | 必须动作 |
| --- | --- | --- | --- |
| run-scoped DebugSession 与预算 | `debug_controller.*` 已实现 session、断点/Watch 数量和暂停超时 | Implemented | 保留并补产品链路回归 |
| before/after node 断点 | DAG Runtime 已上报边界，单元测试存在 | Implemented and tested | 增加 cache-hit、失败和跳过节点断言 |
| event 断点 | Simulation Runtime 已上报 before/after event | Implemented, integration unverified | 增加 scheduler 事件断点 E2E |
| Step Over | 当前仅以 `after_node + node_id` 匹配起点 | Defective | 同时匹配 asset、call-site、node，防止嵌套帧同名节点误停 |
| Step Into | 当前在 `callable_enter` 边界暂停 | Partial | 调整为进入子 CallFrame 后首个可执行 before-node 边界；普通节点退化为 Step Over |
| Step Event | after-event 边界存在 | Implemented, deterministic E2E missing | 增加一次只消费一个 activation 的测试 |
| 调用栈 | Language Runtime 维护 CallFrame | Implemented | paused Snapshot 写入有界调用栈摘要 |
| node/callable Watch | node pin JSON 字段和 artifact 摘要已实现 | Partial | 验证 schema 字段归属，不以任意 JSON 路径替代 schema 审计 |
| state Watch | pending/committed 状态读取已实现 | Partial | 增加 commit/rollback 状态矩阵 |
| event payload Watch | 未发现 capture 路径 | Missing | 在 event safe boundary 生成有界摘要，禁止任意表达式 |
| Trace debug channel | DAG boundary 有 `debug.boundary` 事件 | Partial | 补 callable enter/return、state commit/rollback、命令和 timeout 事件 |
| RunSnapshot debug facts | session、state、reason、step、watch digest 已写入 | Partial | 增加 call stack、当前 boundary、pending/committed、cache-hit atomic facts |
| AppHost interactive | 命令入口已存在 | Implemented, E2E missing | 增加 start-hit-watch-step-continue-snapshot 测试 |
| FastAPI | DTO/router/service 已存在 | Contract only | 增加真实 interactive-host 链路测试，不只检查 OpenAPI 路径 |
| process plugin 黑盒边界 | 设计上由节点调用前后边界覆盖 | Unverified | 增加 worker timeout/crash 后调试会话和 Engine 健康测试 |
| checkpoint/resume | 未发现调试暂停恢复一致性证据 | Missing evidence | 增加 pause Snapshot 与连续运行对照 |
| 100 次事件调试重放 | 未发现专项证据 | Missing evidence | PBE-06/PBE-09 前完成 |
| line/branch/sanitizer | 历史记录为 debug source line 95.5%；branch、sanitizer 未认证 | Certification open | 不得标记 Verified |

## PBE-07 逐项审计

| 设计要求 | 代码事实 | 审计状态 | 必须动作 |
| --- | --- | --- | --- |
| 独立 `openocean_apkg_validator` | target、CLI 和 validator API 已存在 | Implemented | 保持 builder/installer/runtime 之外的独立入口 |
| static/install/health/smoke/resource | 已提交并有单元测试 | Implemented and tested | 复跑当前基线 |
| 隔离临时 store | validator 使用 isolation root | Implemented | 检查所有失败路径清理 |
| candidate-declared fault fixture | 当前工作区正在增加版本化 fixture | In progress, uncommitted | 完成 schema、digest、路径安全和包内声明校验 |
| fault profile | 当前工作区正在实现 crash/timeout/bad-json/id/output-limit | In progress, unverified | 每个 fault 后立即 healthy run，并检查 lease/worker/shared allocation 归零 |
| full profile | 当前工作区正在组合全部 profile | In progress, unverified | 明确 fail-closed 规则与最终 quiescence |
| 正式 store 不污染 | 基础测试存在，fault/full 尚未复核 | Partial | fault/full 全链路验证临时 store 删除和正式 store 不变 |
| coverage/sanitizer | 未形成 PBE-07 最终证据 | Certification open | 留到 PBE-07/PBE-09 门禁，不得标记 Verified |

## PBE-08 启动约束

在前置缺口关闭前，PBE-08 只允许推进以下独立切片：

1. `content_digest` 与 `execution_digest` 分离。
2. revision-aware `set_node_metadata` 原子 patch。
3. 只读、按 run-id 受限的 Trace 查询契约。
4. 固定可缩放 Studio shell 和不依赖调试语义的项目导航骨架。

以下集成必须等待相应前置验证：

- Debug toolbar、Watch、Call Stack：等待 PBE-06 语义修复和产品 E2E。
- 插件认证结果面板：等待 PBE-07 fault/full 提交并验证。
- PBE-08 浏览器认证：等待上述两项成为稳定公共契约。

## 状态规则

- PBE-06：`Implementing`。
- PBE-07：`Implementing`。
- PBE-08：`Implementing`，仅代表已开始，不代表前置已完成。
- 任何阶段只有在设计矩阵、自动化证据、覆盖率和配置的 sanitizer 证据完整后，
  才能标记 `Verified`。

## 2026-07-13 修复补记

以上发现保留为审计时点记录。随后完成并复核了以下功能修复：

- PBE-06 Step Over 同时匹配 asset、call-site 和 node 身份。
- PBE-06 Step Into 在子 CallFrame 的首个可执行节点暂停。
- Event payload Watch 使用显式 interface/method 身份。
- Debug Snapshot 写入当前 boundary 和有界 call-stack 摘要。
- PBE-07 candidate-declared fault fixture 与 `fault/full` profile 已实现并进入全量回归。

这些修复不等于 PBE-06/PBE-07 已 `Verified`。确定性重放、真实产品链 E2E、
覆盖率以及配置的 sanitizer 证据仍是开放认证项。
