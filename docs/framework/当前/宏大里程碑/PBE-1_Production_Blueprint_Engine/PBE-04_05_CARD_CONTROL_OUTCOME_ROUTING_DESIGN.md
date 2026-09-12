# PBE-04/05 卡片控制出口与全局失败路由设计

日期：2026-07-16
状态：Functionally Verified

## 目标

将每个可执行插件节点的控制出口固化为可编译、可恢复和可审计的正式契约：

```text
In -> Plugin -> Done
             -> Failed -> explicit recovery
                       -> Graph Failed (default)
```

`Graph Failed` 是 Framework 终态，不是插件、隐藏节点或隐藏边。Studio 在未连接的失败出口旁明确显示“默认失败路由 -> 图失败”。

## 作者态事实

- `BlueprintDocument.graph.control_policy` 保存版本化的未处理失败策略；v1 唯一允许值为 `graph_failed`。
- exec 输出 pin 保存 `outcome_id`、`outcome_class` 和 `terminal_allowed`，不能依赖 `failed` 字符串猜测语义。
- 显式恢复路径保存为普通 exec edge；默认失败路由不写入 edge。
- graph policy、pin outcome 和显式 exec edge 均进入 execution digest。

## 编译与运行

- ExecutionPlan v5 为每个 exec outcome 生成 `explicit_successor`、`graph_failed` 或 `activation_complete` 路由。
- 节点失败且存在显式 Failed 后继时，原节点保留失败事实并标记 `failure_handled=true`，恢复 token 继续执行。
- 节点失败且没有显式 Failed 后继时，Runtime 进入 Graph Failed 并停止调度。
- 已处理失败后的成功终态为 `completed_with_recovery`，不得伪装成普通成功。
- 插件进程只接收 Stable ABI payload/artifact，不接收 ExecutionToken 或 Graph 句柄。

## SDK 与 Studio

- `interface_bind` 的 `exec_action` 默认生成 `in/done/failed`；开发者可声明额外 outcome，但不能移除失败出口。
- Official Builder、Validator、Installer、Template Catalog 和 Studio 使用同一份 PackageSpec outcome metadata。
- Studio 根据后端模板显示默认失败路由；显式连线后改为“失败 -> 已连接”，删除连线后恢复默认提示。

## 审计与兼容

- RunSnapshot 记录 outcome、route kind、原始失败、恢复目标和 Graph Failed 来源。
- Trace 记录 `control.outcome_routed` 与 `graph.terminal_entered`。
- Checkpoint 保存已处理失败集合和待执行恢复 token。
- 旧 Blueprint 缺少 control policy 时迁移为 `graph_failed`；旧 APKG 必须重新构建，不保留长期按 pin 名推断的产品路径。

## 验收

1. 未连接 Failed 的运行失败并进入 Graph Failed。
2. 显式 Failed 恢复链执行后，run 为 `completed_with_recovery`。
3. 原失败节点在 Snapshot 中仍为 failed 且 `failure_handled=true`。
4. Studio、Console、Snapshot、Trace 和 HTML Report 对终态没有矛盾。
5. OOB Compute/SHD Writer 正常、默认失败、显式恢复三条浏览器链路通过。

## 2026-07-17 收口记录

- Core、SDK、AppHost、FastAPI 与 Studio 的控制出口契约已统一落地。
- 真实 OOB 浏览器链路确认：Writer 未连接 `Failed` 时进入 Graph Failed；连接恢复 `Return` 后为 `completed_with_recovery`。
- 失败 Writer 在恢复运行的 Snapshot 中保持 `failed=true`、`failure_handled=true`，恢复节点正常完成。
- 默认失败路由不产生隐藏 Edge；显式恢复路由是 BlueprintDocument 中可审计的普通 exec edge。
- 全量验证结果记录于同日开发日志。覆盖率、sanitizer 与 soak 继续由 PBE-09 管理。
