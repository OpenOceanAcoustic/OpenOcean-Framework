# APKG 驱动节点卡片 v1

## 目标

Studio 必须作为通用插件节点渲染器。插件与节点的类型名称、角色、端点、字段、控件、分组、默认值和说明均来源于已安装 `.apkg` 的 canonical package spec、manifest、interface schema 与 editor metadata，不得在前端逐插件硬编码。

## 名称语义

- `plugin_display_name`：包级名称，由 `.apkg` manifest 提供。
- `type_display_name`：节点类型名称，由 `.apkg` node manifest 提供。
- `instance_alias`：用户对单个蓝图节点设置的可选别名，保存在 `BlueprintDocument.graph.nodes[].metadata.ui.instance_alias`。
- 卡片主标题优先显示 `instance_alias`；未设置时显示 `type_display_name`。
- 设置别名后仍展示类型名称、插件名称、版本和稳定 ID，避免别名掩盖真实类型。
- 别名只属于作者态，不修改 manifest、interface hash、插件身份或执行语义。

## 数据链路

```text
.apkg manifest/package-spec/interface/editor metadata
-> OpenOceanEngine BlueprintNodeTemplate catalog
-> AppHost/FastAPI DTO
-> Studio generic NodeCard
-> optional instance_alias in BlueprintDocument
```

## 边界

- 前端不得出现 OOB、SHD Writer 或第三方插件的产品名称常量。
- 前端只实现通用角色分组和结构化 widget 渲染规则。
- 包不能注入任意 HTML、JavaScript 或 CSS。
- 节点实例删除、别名修改仍通过 revision-aware GraphPatch，不形成前端旁路。
- 运行中或暂停时禁止修改实例别名。

## 验收

- 改变 `.apkg` 中插件或节点名称，重新安装后节点库和卡片自动显示新名称，无需修改 TypeScript。
- Graph 中存在旧 `display_name` 时，以当前已安装 `.apkg` NodeTemplate 为类型事实源。
- 用户实例别名可保存、重载和清除；类型名称始终可审计。
- 未安装或元数据损坏时显示稳定 ID fallback，并产生诊断，不猜测插件名称。

## 验证结果

- 状态：`Functionally Verified`。
- `BlueprintNodeTemplate.plugin_display_name` 由已安装包的 manifest `name` 生成，并经 AppHost/FastAPI DTO 传递到 Studio。
- 节点类型名以当前已安装 APKG 模板为准，即使 Graph 内保留旧 `display_name` 也不会覆盖包契约。
- Studio 节点库按 APKG `node_role` 动态分组，不再只枚举 OOB、算法、适配器和输出三种演示路径。
- OOB 专用插件 ID、版本和本机包路径已从 Studio 启动默认值移除。
- 实例别名通过 revision-aware `set_node_metadata` 写入 `metadata.ui.instance_alias`，不修改插件类型、接口摘要或执行身份。
- 验证证据：C++ Engine 定向测试 2/2，Python 26 passed / 1 skipped，UI 26/26，生产构建通过，真实 Chromium OOB Compute -> SHD Writer E2E 1/1。
- 运行中 FastAPI 已重启，`/blueprint/node-templates` 返回 0 个空 `plugin_display_name`，并识别 2 个已安装 OOB 模板。

## 插件库隔离修复（2026-07-14）

- 根因：Studio 过去只排除了 `compatibility` 模板，导致 Core 的 PBE-05 `Entry/Return/Call/Event/State` 语言模板被误显示在“已安装插件节点库”。
- 修复：插件节点库现在取 `NodeTemplate catalog` 与 `plugin store registry` 的严格交集；只有真实安装的 `.apkg` 节点可见。
- Core Builtin 与 Blueprint Language 模板继续保留在引擎中，但不再冒充已安装插件；以后只能由各自专用面板按需展示。
- 当前测试插件仓库只有 `openocean.demo.oob@1.3.0` 与 `openocean.demo.oob_shd_writer@1.1.0`，分别承担计算和 SHD 输出，共同构成唯一演示链路。
- 磁盘目录与 `registry.json` 一致，没有发现孤儿安装目录，因此未执行破坏性删除。
- 验证：节点库隔离测试通过，UI 全量 26/26，TypeScript 与 Vite 生产构建通过。

## 连线删除语义（2026-07-14）

- 用户选中蓝图连线后可按 `Delete` 或 `Backspace` 删除。
- Studio 调用正式的 `DELETE /sessions/{session_id}/graph/connections/{edge_id}`，不只修改 React Flow 本地状态。
- 删除成功后以 Engine 返回的 Graph 和 revision 重建画布；失败或运行期禁止编辑时重新加载 BlueprintDocument，防止视觉状态与后端事实漂移。
- 真实浏览器测试验证画布 edge 数量与 BlueprintDocument edge 数量同步变化，OOB Demo 其余链路继续通过。

## 运行失败可见性修复（2026-07-14）

- 现场 run 已发起但在 `request_validation` 阶段失败，缺少 SHD Writer 必填字段 `plot_type` 与 `relative_path`；Worker 未启动，因此预期 Snapshot/Report 路径没有对应文件。
- Studio 点击运行后立即打开“输出”面板；终态明确显示 `run completed/failed`，失败时自动回到日志视图并展示结构化 diagnostics。
- 修复现场 BlueprintDocument 后完成真实运行 `ui-repair-1783960856911`，导出 `results/oob-output.shd`，大小 4,092,088 bytes。
- 导出根目录为 Engine `export_root`，当前本地服务解析到 `service_workspace/exports/`。
