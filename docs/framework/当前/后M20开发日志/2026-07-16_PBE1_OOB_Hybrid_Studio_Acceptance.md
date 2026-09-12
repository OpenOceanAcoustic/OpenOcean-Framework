# PBE-1 OOB Hybrid Studio Acceptance

日期：2026-07-16
状态：Functional Gate Passed; Production Certification Pending

## 目标

以真实 OOB Compute 和 OOB SHD Writer 两个进程级 `.apkg` 验收 Studio 混合蓝图：

```text
Flow.Entry -> Flow.Branch
  true  -> OOB Compute -> OOB SHD Writer -> Return
  false -> Return
```

这不是 mock 控制流演示。通过条件必须同时包含真实插件安装、字段级 Dataflow、
exec token 控制、SharedArtifact 传输、真实 SHD、RunSnapshot 和 Trace。

## 实施结果

- FlowNode 已按后端 socket schema 渲染未连接数据输入，Branch condition 使用 checkbox 并写入 BlueprintDocument。
- Flow Inspector 已与插件 Inspector 分型，流程节点不再因错误解引用 PluginNodeData 使 Studio 白屏。
- Studio 增加显式“刷新蓝图”，可显示由 FastAPI 高层 exec-connection 契约提交的控制边。
- 真实 OOB 验收暴露并修复了 Core 缺陷：NodeActivationEngine 原先按下游 `edge.schema_id` 复制上游数据，导致跨 schema declarative mapping 在相邻 exec activation 间丢失。现在按 `connection.upstream_schema_id` 复制，再由 M13 mapping 生成下游 schema。
- 真实 OOB 验收还暴露并修复了 Hybrid Trace 断链：activation 子 `RunContext` 原先未共享父 run 的 TraceRecorder，导致进程级 worker 事实只进入 Snapshot、未进入 `.ootrace`。现在子上下文共享 recorder，但仍由父 run 唯一 finalize。
- 新增 Core 回归测试覆盖不同上下游 schema 的 activation mapping，以及子 executor process Trace 的保留。
- Studio 连接状态改为按 `node_id + handle_id` 隔离；相同字段 socket 不再跨节点互相隐藏。普通字段编辑器在 BlueprintDocument 刷新后同步其显示值。

## 真实证据

- OOB Compute：`openocean.demo.oob@1.4.0`；包内 digest `xxh256:4e45700308f642313c9b757aa24d3a05c2d2bee232cbf04c29b1a0d98d6281c2`；`.apkg` 文件 SHA256 `77c9ac90e95a895d47adedd5d3812d3cb6615602cbbd74f67901c37426c2e98f`。
- OOB SHD Writer：`openocean.demo.oob_shd_writer@1.2.0`；包内 digest `xxh256:439824acbb24df1bdee0fac67ca9f6fb5141ee0521dd83b907f734b54dde3852`；`.apkg` 文件 SHA256 `8f03a43b7503fa966cf817a42e6c464e07f22f5295eecc727f9d096ef8f873b1`。
- true 分支生成临时受控输出 `absolute-exports/oob-hybrid-true-<nonce>.shd`，大小 4,092,088 bytes，SHA256 `cf49fb59458662c36325c22b6eb1174ed7a2e777b3d5ee9bc1b40696a58fe88d`；文件实算摘要必须等于 Snapshot 的 `process.worker.output.export.sha256`。
- true Snapshot：`execution_model=hybrid_token`，OOB Compute 与 SHD Writer completed，false Return 为 `skipped_by_control`。
- false Snapshot：OOB Compute、SHD Writer 与 true Return 为 `skipped_by_control`，false Return completed；不存在 false 输出文件。
- false Trace 使用 `control.node_skipped` 记录 OOB 与 Writer 未激活；exec token 未进入 Stable ABI。

## 回归门禁

- C++ Debug build：通过。
- CTest：97/97 passed。
- Python：30 passed、1 skipped。
- UI Vitest：45/45 passed；TypeScript/Vite production build 通过。
- 普通 Playwright：4/4 passed。
- 真实 OOB/Composite Playwright：3/3 passed；混合验收另行定向复跑 1/1 passed。
- `git diff --check`：通过。

## 实施与验收

详细步骤见：

`当前/宏大里程碑/PBE-1_Production_Blueprint_Engine/PBE-04_05_OOB_HYBRID_STUDIO_ACCEPTANCE.md`

run id 与输出路径含时间 nonce，测试成功后工作区会安全清理，因此不作为持久标识；稳定的包 digest、文件摘要、Snapshot/Trace 断言和测试源代码构成可重复审计证据。

## 边界

- exec token 不进入 Stable ABI。
- OOB/SHD 字段仍由插件包定义，Core 不获得水声物理语义。
- 本轮未扩展 ForEach/While 产品交互，未修改插件进程内部循环。
- 本轮不做 LCOV、ASAN/UBSAN；这些继续作为生产认证阻塞项。
