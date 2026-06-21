# M13.3 GraphCompiler 契约集成实施计划

日期：2026-06-21

目标仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`

## 1. 目标

M13.3 的目标不是执行 adapter，也不是定义统一物理数据本体，而是让 GraphCompiler 在编译阶段理解 M13 contracts：

```text
Blueprint Graph
  -> PayloadSchema / FieldBinding / AdapterRegistry dry-run
  -> ExecutionPlan connection contract
  -> Cache fingerprint 覆盖连接决议
```

完成后，ExecutionPlan 必须固化每条数据边的连接决议，Runtime 不再需要猜测 UI 私有状态。

## 2. 设计约束

- 默认编译行为必须兼容旧图；M13.3 严格契约检查通过 `CompileOptions` 显式开启。
- 严格模式下，无 `schema_id`、未注册 payload schema、非法 binding、未确认有损 adapter、无 adapter/mapping 的跨 schema 连接必须拒绝。
- direct binding、declarative mapping、adapter 三类成功路径必须进入 ExecutionPlan。
- rejected 路径必须以结构化 diagnostic 表达，不生成 plan。
- adapter 继续是一等模块；官方、社区、第三方 adapter 均通过同一 manifest/registry 进入编译器。
- Edge connection contract 必须进入 JSON round-trip 与 ExecutionPlan fingerprint，避免 cache 漏掉 adapter/mapping 选择。

## 3. 公共接口调整

### 3.1 CompileOptions

新增：

- `enforce_payload_contracts`
- `lossy_adapter_confirmed`
- `payload_schemas`
- `adapters`
- `field_bindings`

其中 `field_bindings` 按 `edge_id` 绑定，表示 UI/插件编辑器已经确认的字段映射。

### 3.2 CompileResult

新增 `connections`，用于 dry-run 风格的连接决议回报：

- `direct_binding`
- `declarative_mapping`
- `adapter`
- `rejected`

### 3.3 ExecutionPlan

新增 `PlanConnectionContract`，挂在 `PlanEdge` 上，保存：

- `resolution`
- upstream/downstream schema
- field bindings
- adapter id/version
- lossy/requires_confirmation

## 4. 编译规则

对每条 data edge：

1. 读取 source pin / target pin 的 schema id。
2. 严格模式下从 `payload_schemas` 查询上下游 schema。
3. 若 schema id 相同，生成 `direct_binding`。
4. 若存在 edge field bindings，则校验 target schema 与 required fields，生成 `declarative_mapping`。
5. 否则调用 AdapterRegistry dry-run。
6. 若 adapter 有损且未确认，拒绝并输出 diagnostic。
7. 若没有 direct/mapping/adapter，拒绝并输出 diagnostic。

## 5. 验收测试

必须新增或扩展单元测试：

- direct binding 被写入 ExecutionPlan，并可 JSON round-trip。
- declarative mapping 被写入 ExecutionPlan，required target fields 有覆盖。
- adapter choice 被写入 ExecutionPlan，包含 adapter version/lossy/confirmation 信息。
- 有损 adapter 未确认时拒绝。
- 跨 schema 且无 binding/adapter 时拒绝。
- 未注册 payload schema 时拒绝。
- ExecutionPlan fingerprint 因 connection contract 变化而变化。

## 6. 非目标

- 不执行 adapter。
- 不接 Runtime artifact lineage。
- 不实现插件编辑器 UI。
- 不生成 Python/C++ SDK stub。
- 不定义具体水声物理字段全集。

## 7. 本次收口标准

- `test_graph_compiler` 覆盖 M13.3 编译路径。
- `test_fingerprint` 覆盖 connection contract 进入 cache fingerprint。
- `ExecutionPlan::to_json/from_json` 覆盖新增字段。
- 相关测试与全量 CTest 通过。

## 8. 实施结果

实施日期：2026-06-21

本次已经完成 M13.3 核心切片：

- 新增 `PlanConnectionResolution` 与 `PlanConnectionContract`，挂载到 `PlanEdge`。
- `ExecutionPlan` JSON round-trip 已覆盖 connection contract。
- `CompileOptions` 新增严格 payload contract 模式：
  - `enforce_payload_contracts`
  - `lossy_adapter_confirmed`
  - `payload_schemas`
  - `adapters`
  - `field_bindings`
- `CompileResult` 新增 `connections`，用于返回每条数据边的 dry-run 风格决议。
- `GraphCompiler` 严格模式下执行 M13 连接决议：
  - 同 schema：`direct_binding`
  - 显式字段绑定：`declarative_mapping`
  - 注册 adapter：`adapter`
  - 无可用路径：`rejected`
- 编译器会拒绝：
  - 未注册 payload schema
  - required target field 未绑定
  - 重复 target binding
  - 有损 adapter 未确认
  - 跨 schema 且无 binding/adapter
- `fingerprint_execution_plan` 已纳入 edge connection contract，adapter id/version、lossy、field binding、mapping operation 都会影响 ExecutionPlan fingerprint。

验证结果：

```powershell
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -R "test_graph_compiler|test_fingerprint|test_payload_contracts|test_run_snapshot" --output-on-failure --timeout 30
cmake --build E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -j 8
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug --output-on-failure --timeout 30
```

最终结果：

- M13.3 相关链路测试：4/4 passed。
- 顺序 full build：passed。
- 全量 CTest：44/44 passed。

边界：

- 本次仍不执行 adapter。
- 本次没有做 Runtime 自动写 RunSnapshot provenance。
- 本次没有实现插件编辑器 UI 与 SDK stub。
- 下一步进入 M13.4 Runtime Integration。
