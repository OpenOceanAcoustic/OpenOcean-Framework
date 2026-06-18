# OpenOcean 2026-06-19 M05 偏移修复与契约收口计划

日期：2026-06-19  
时区：Asia/Shanghai  
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`  
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景

本轮审计范围为 M00-M05 代码与当前文档事实源、开发大纲、被动声纳方程思想钢印之间的一致性。

审计结论：M00-M05 主方向没有偏移。代码已经形成：

```text
Core Datatypes
  -> Schema / Plugin Manifest
  -> Blueprint Graph
  -> Pin Type System
  -> Graph Compiler
  -> ExecutionPlan v0
```

M05 单测已经覆盖完整被动声纳主链路：

```text
Source / SL
  -> Environment
  -> Propagation / TL
  -> Noise + Reverberation / NL + RL
  -> Receiver + Array / DI
  -> Signal Synthesis
  -> Signal Processing
  -> Result Sink
```

但 M05 完成度声明略乐观，仍存在几个契约收口偏移点，需要在进入 M06 Runtime 对接前修复。

## 2. 偏移点

### P1-1：输入模式和流式模式被放在 UI metadata 中

当前 `GraphCompiler` 使用 `NodeMetadata::ui["input_mode"]` 和 `NodeMetadata::ui["streaming_mode"]` 判断外部输入与流式边界。

这与思想钢印存在轻微偏移：UI 是表达层，不应承载编译器可执行语义。输入模式与流式模式应作为 Graph/Manifest 的显式契约字段，而不是 UI 扩展字段。

修复目标：

- 在 Blueprint `Node` 上增加显式 `input_mode`、`streaming_mode` 字段。
- JSON round-trip 保留这两个字段。
- `GraphCompiler` 改读显式字段。
- 保留 UI metadata 只用于布局、注释、视图状态。

### P1-2：示例 workflow 与 M05 golden workflow 不一致

当前 `examples/workflows/sonar_mock_workflow.json` 仍是旧短链路，缺少 Noise、Reverberation、Receiver、ResultSink，并且传播产品类型未细分到 capability-bearing type id。

修复目标：

- 示例 workflow 追平 M05 单测中的完整被动声纳链路。
- 使用明确 PinType id，例如 `acoustics.PropagationProduct.impulse_response`。
- 外部文件输入通过 `adapter_id`、`dataset_mapping_id`、`input_mode` 表达。

### P1-3：缺少从示例文件进入编译器的 compile-only 集成门禁

当前 M05 单测手写 Graph 与 TypeRegistry，能证明编译器能力，但不能证明示例文件、Graph JSON、PinType、Compiler 之间已经形成门禁闭环。

修复目标：

- 增加测试：读取 `examples/workflows/sonar_mock_workflow.json`。
- 反序列化为 Blueprint Graph。
- 使用 M04 TypeRegistry 编译为 ExecutionPlan。
- 校验完整主链路、adapter/mapping、ExecutionPlan round-trip。

### P2-1：ExecutionPlan v0 信息仍偏薄

当前 ExecutionPlan 已保存 node、plugin、schema、type、adapter、dataset mapping、topological order，但还未完整保存 plugin version、physical assumption、cache fingerprint input、provenance input。

本轮不扩大为完整 M06/M10/M11 设计，只做以下收口：

- 确保 input/streaming mode 进入 PlanNode。
- 保留 type_id、schema_id、contract_version、adapter_id、dataset_mapping_id。
- 将完整 physical assumption、cache/provenance 输入留到 M06/M10/M11 对接计划继续补齐。

## 3. 本轮修复范围

本轮只修改 M03/M05 交界处和示例测试：

```text
cpp/include/openocean/blueprint/node.hpp
cpp/src/blueprint/graph.cpp
cpp/include/openocean/compiler/execution_plan.hpp
cpp/src/compiler/execution_plan.cpp
cpp/src/compiler/graph_compiler.cpp
cpp/tests/unit/blueprint/test_blueprint_graph.cpp
cpp/tests/unit/compiler/test_graph_compiler.cpp
examples/workflows/sonar_mock_workflow.json
```

不做：

- 不接 M06 Runtime。
- 不接真实 Bellhop/PE/AI provider。
- 不改插件 ABI。
- 不让 Compiler 执行算法。
- 不把主契约塞入 ParameterSet 或任意 JSON。

## 4. 验收标准

1. `GraphCompiler` 不再依赖 UI metadata 判断 input/streaming 编译语义。
2. 示例 workflow 覆盖完整被动声纳主链路。
3. 从示例 workflow 文件可编译出 ExecutionPlan v0。
4. 负向测试仍能拒绝 pressure_field 误接 impulse synthesis、Receiver 误标 DT、缺 adapter/mapping、TCP 非流式目标等错误。
5. 根目录构建和 CTest 全量通过。

建议验证命令：

```powershell
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

## 5. 声纳方程角色影响

本轮影响 M03 Blueprint Graph 与 M05 Graph Compiler 的契约边界，不改变 M01 声学数据对象。

受影响角色：

- Source / SL：外部文件输入通过 adapter/mapping/input_mode 显式进入。
- Propagation / TL：示例 workflow 使用 capability-bearing propagation product type。
- Noise / Reverberation：示例 workflow 恢复为一等链路节点。
- Receiver / Array / DI：示例 workflow 恢复 Receiver 到 Synthesis 的显式连接。
- Synthesis / Processing / Result：compile-only chain 进入 ExecutionPlan。

可审计性判断：

- 单位、坐标、采样：继续由 M04 PinType 校验。
- 能力：继续由 M04 PinType required/provided capability 校验。
- 诊断：继续保留 node、pin、field_path、suggestion。
- 缓存与快照：本轮只保留输入字段，完整 fingerprint/provenance 在 M06/M10/M11 前补齐。

## 6. 退出结论

完成本计划后，M05 可作为“契约编译器收口候选”进入 M06 Runtime 对接；但 M06 开始前仍应单独补一份 ExecutionPlan v0 到 Runtime/Cache/RunSnapshot 的字段映射审计。
