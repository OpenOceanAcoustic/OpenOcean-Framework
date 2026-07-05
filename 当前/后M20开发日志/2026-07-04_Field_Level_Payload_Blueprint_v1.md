# Field-Level Payload Blueprint v1

Date: 2026-07-04
Status: Verified

## Summary

本切片把插件节点从 `bellhop_payload: json` 黑盒升级为字段级蓝图交互。Bellhop 入参/出参由插件 `.apkg` 的 `interface_bind/editor schema` 暴露，UI 按字段渲染输入框与连线端口，运行时通过 node payload 与 edge `field_bindings` 合成最终输入。

主线不变：

```text
Frontend React Flow
-> FastAPI REST Control Plane
-> openocean_app_host interactive
-> OpenOceanEngine
-> Runner
-> DAG Runtime
-> process plugin
-> RunSnapshot / HTML Report
```

## Design Boundary

- 字段来自插件 schema，不由 Framework Core 定义水声统一物理契约。
- 固定字段值走 `set_node_payload_json` 保存为 node default payload。
- 字段连线走 `edge.field_bindings`，source 使用 `upstream_field`，target 使用字段点路径。
- Runtime 只做 JSON 字段 overlay 与已有 M16 declarative mapping，不做物理单位换算、reshape、slice 或语义适配。
- 数组字段 v1 作为整体字段编辑/连线，不展开数组元素级端口。

## Implementation Targets

- SDK / `.apkg`
  - 扩展 `EditorFieldSpec` editor metadata：`group`、`visibility`、`widget`、`connectable`。
  - Bellhop request schema 从顶层 `bellhop_payload` 扩展到叶子字段路径，例如 `bellhop_payload.freq`、`bellhop_payload.RunType`、`bellhop_payload.Box_r`。
  - `.apkg` 的 `editor/payloads/*.json` 保留字段顺序、默认值、分组与显示策略。

- Core Runtime
  - `FieldBinding.target_field` 支持点路径写入。
  - Declarative mapping 使用 overlay：先读取目标 pin 已有 payload，再用连线字段覆盖。
  - 非法路径、非 object 中间节点、重复 target、缺 upstream field 进入结构化 diagnostics。

- FastAPI / UI
  - `/plugins/{plugin_id}/{plugin_version}/inspect` 继续作为插件字段事实源。
  - React Flow 插件节点显示字段级 Inputs/Outputs。
  - Inspector 渲染固定值输入控件，并标记被连线驱动的字段。

## Acceptance

- C++ targeted tests 覆盖嵌套 target path、default payload overlay、非法路径和 provenance。
- Python tests 覆盖 inspect 返回叶子字段与 graph patch 可回读。
- UI build 通过，Bellhop 节点展示字段级 schema。
- OOB 链路可运行：install -> load sample -> edit field -> validate -> run -> snapshot/report。

## Verification

- `cmake --build --preset gcc-debug`: passed.
- `ctest --preset gcc-debug -R "test_execution_plan_runtime|test_protocol_worker_runtime|test_sdk_toolchain|test_editor_exporter|test_openocean_engine|test_openocean_app_host" --output-on-failure`: 6/6 passed.
- `ctest --preset gcc-debug --output-on-failure`: 71/71 passed.
- `py -3.12 -m pytest py/tests -q`: 13/13 passed.
- `npm run build` in `ui/`: passed.
- `git diff --check`: passed with only CRLF conversion warnings.

## Follow-ups

- Bellhop TL/ray/arrival/shd 输出 artifact layout 拍定后，再展开更多输出字段。
- 若未来需要数组元素级端口，应作为单独切片增加 audited path/index 编辑语义。
