# PBE-04/05 OOB Hybrid Studio Acceptance Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use `superpowers:test-driven-development` to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 用真实 OOB `.apkg` 证明 Studio 可以编辑、编译并运行同一张图中的 Dataflow 与 `hybrid_token` 控制流。

**Architecture:** Studio 只提交 BlueprintDocument、固定字段值、data edge 和 exec edge。GraphCompiler 生成 ExecutionPlan v4，Runner 选择 HybridTokenExecutor；OOB Compute 与 OOB SHD Writer 仍通过进程协议、Stable ABI 和 SharedArtifact 数据面运行。分支条件属于 Framework `Flow.Branch`，不进入插件 ABI。

**Tech Stack:** C++20、OpenOceanEngine、FastAPI/AppHost、React 19、React Flow、Playwright、真实 OOB Compute/SHD Writer `.apkg`。

**Status:** Functional Gate Passed; Production Certification Pending（2026-07-16）。

## Global Constraints

- 验收必须使用 `OpenOcean-Framework-Plugin-Bellhop/dist/oob_compute.apkg` 与 `oob_shd_writer.apkg`，不能用 mock 替代最终判定。
- Core 不定义 OOB/SHD 物理字段；字段契约只来自 `.apkg`。
- exec token 不进入 Stable ABI；插件只收 PayloadEnvelope 与 ArtifactDescriptor。
- `condition=true` 必须产生真实 SHD；`condition=false` 必须跳过 OOB 与 Writer，且不得产生目标文件。
- Snapshot 和 `.ootrace` 是审计证据；UI 日志只能作为实时观察。
- 不触碰代码仓库既有未跟踪 `artifacts/` 与根 `node_modules/`。

---

## Acceptance Graph

```text
Flow.Entry.out
  -> Flow.Branch.in

Flow.Branch.then
  -> OOB.Run.in
  -> OOB.ShdWriter.in
  -> Flow.Return.in

Flow.Branch.else
  -> Flow.Return-2.in

Data plane:
OOB.Run.output::pressure_field -> OOB.ShdWriter.input::field
OOB.Run compatible metadata fields -> OOB.ShdWriter inputs
```

`Flow.Branch.condition::value` 使用节点内 checkbox 编辑并写入
`BlueprintDocument.node_payloads[branch].value`。插件节点 exec socket 由 `.apkg`
PackageSpec 的 `activation_mode=exec_action` 生成，不由前端硬编码。

### Task 1: 固化真实浏览器红灯测试

**Files:**
- Create: `ui/e2e/real/oob-hybrid-control.spec.ts`
- Reuse: `ui/e2e/real/oob-visual-closure.spec.ts`

**Interfaces:**
- Consumes: `set_graph_execution_model`、`create_node_from_template`、`connect_exec_sockets`、节点字段编辑 API。
- Produces: 可重复执行的真实 OOB true/false 分支验收。

- [x] 写测试：安装两个真实包，选择混合控制流，拖入 Entry、Branch、两个 Return、OOB Compute 与 Writer。
- [x] 连接全部 exec/data socket，并在 Branch 卡片内设置 `condition=true`。
- [x] 运行测试并确认 FlowNode 编辑、Inspector 与跨 schema activation 数据可见性缺口。
- [x] 用组件红灯、Core 红灯和真实浏览器失败现场保留实现前证据。

### Task 2: 补齐 Framework Flow 节点字段编辑

**Files:**
- Modify: `ui/src/components/FlowNode.tsx`
- Modify: `ui/src/blueprint/toReactFlow.ts`
- Modify: `ui/src/studio/ScratchStudio.tsx`
- Modify: `ui/src/studio/blueprint/SocketInspector.tsx`
- Test: `ui/src/components/FlowNode.test.tsx`
- Test: `ui/src/blueprint/toReactFlow.test.ts`

**Interfaces:**
- Consumes: `BlueprintSocketDescriptor`、BlueprintDocument node payload。
- Produces: data socket 的内嵌 checkbox/number/json 编辑与 revision-aware 持久化。

- [x] 先写组件测试：Branch 显示 Condition checkbox，切换后回调包含 `node_id/pin_id/field_path/value`。
- [x] 运行测试并确认当前 FlowNode 没有编辑器而失败。
- [x] 让 FlowNode 仅为未连接 input data socket显示 schema 驱动控件；exec socket 不显示字段控件。
- [x] 将 payload、connectedHandles、disabled 与 `onFieldValueChange` 注入 FlowNodeData。
- [x] 修正 Inspector 对 flow node 的类型分支，避免按 PluginNodeData 解引用不存在的 inputs。
- [x] 运行 UI 单元测试并保持绿色。

### Task 3: 真实 OOB true-path 验收

**Files:**
- Modify: `ui/e2e/real/oob-hybrid-control.spec.ts`

**Interfaces:**
- Consumes: HybridTokenExecutor、ProtocolWorkerRuntime、SharedArtifact、SHD Writer。
- Produces: 真实 SHD、RunSnapshot 与 Trace 证据。

- [x] 使用受控 OOB payload，设置 `condition=true` 与绝对输出路径。
- [x] Validate 成功且执行计划声明 `hybrid_token`。
- [x] Run 后目标 SHD 存在，大小 4,092,088 bytes，SHA256 为 `cf49fb59458662c36325c22b6eb1174ed7a2e777b3d5ee9bc1b40696a58fe88d`，并与 Snapshot Writer 审计值一致。
- [x] Snapshot 包含两个插件版本、`execution_model=hybrid_token`、OOB/Writer succeeded 和控制 provenance。
- [x] Trace 包含 OOB 与 Writer 的 node/process 事件。

### Task 4: 真实 OOB false-path 验收

**Files:**
- Modify: `ui/e2e/real/oob-hybrid-control.spec.ts`

**Interfaces:**
- Consumes: 同一 BlueprintDocument 的 Branch 固定输入更新。
- Produces: 未选分支不启动插件的可审计证据。

- [x] 运行结束后将 Branch condition 改为 `false`，并使用新的不存在目标路径。
- [x] Validate 与 Run 成功。
- [x] 新目标 SHD 未出现。
- [x] Snapshot 中 OOB、Writer 与 true-return 为 `skipped_by_control`，else-return 成功。
- [x] Trace 以 `control.node_skipped` 记录 OOB 与 Writer 未被激活。

### Task 5: 全量回归与审计收口

**Files:**
- Modify: `当前/后M20开发日志/2026-07-16_PBE1_OOB_Hybrid_Studio_Acceptance.md`
- Modify: `当前/POST_M20_DEVELOPMENT_CHANGELOG.md`

- [x] 执行 `cmake --build --preset gcc-debug`。
- [x] 执行 `ctest --preset gcc-debug --output-on-failure`：97/97。
- [x] 执行 `python -m pytest py/tests -q`：30 passed、1 skipped。
- [x] 执行 `npm --prefix ui run test` 与 `npm --prefix ui run build`：45/45 且生产构建通过。
- [x] 执行普通 Playwright 4/4 和真实 OOB Playwright 3/3。
- [x] 执行 `git diff --check`。
- [x] 记录测试数量、真实输出路径/摘要和未完成的 LCOV/sanitizer 门禁。

## Exit Criteria

- Studio 能在同一张图中展示并连接 data socket 与 exec socket。
- Branch 条件可由 schema 驱动控件编辑、导出、重载和运行。
- true-path 产生真实 SHD；false-path 证明 OOB 进程链未被激活。
- 两次运行的 Snapshot 对每个节点都有一致的 succeeded/skipped_by_control 状态。
- 现有 Dataflow OOB Demo 不回归。
- 覆盖率和 sanitizer 未执行时，PBE-04/05 仍保持 `Implementing / functional gate passed`，不得宣称 Production Closed。
