# M03 Blueprint Graph 开发报告

日期：2026-06-18  
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`  
文档依据：

- `当前/智能体工作包/C++模块/M03_cpp_blueprint_graph.md`
- `执行计划/2026-06-18_固定数据契约与SDK_UI转译方案/README.md`

## 1. 开发结论

本次完成 M03 Blueprint Graph 的最小可用骨架：

```text
Pin / Node / Edge / SubGraph / GraphMetadata
  -> Graph 增删查 API
  -> GraphValidationResult + Diagnostic
  -> nlohmann ADL JSON
  -> GraphSerializer
  -> sonar mock workflow 示例
```

该实现保持 M03 边界：Graph 是用户表达层，不接 Runtime，不执行插件算法，不保存 SDK 私有类型。

## 2. 代码变更

新增公共契约：

- `cpp/include/openocean/blueprint/pin.hpp`
- `cpp/include/openocean/blueprint/node.hpp`
- `cpp/include/openocean/blueprint/edge.hpp`
- `cpp/include/openocean/blueprint/graph.hpp`
- `cpp/include/openocean/blueprint/serializer.hpp`

新增实现：

- `cpp/src/blueprint/graph.cpp`

新增测试与示例：

- `cpp/tests/unit/blueprint/test_blueprint_graph.cpp`
- `examples/workflows/sonar_mock_workflow.json`

## 3. 功能说明

Blueprint Graph 支持：

- `Graph`、`Node`、`Pin`、`Edge`、`SubGraph` 的稳定 ID。
- data edge 与 exec edge 的基础区分。
- Node/Graph UI metadata 与执行契约分离。
- `schema_id`、`contract_version`、`adapter_id`、`dataset_mapping_id` 预留字段。
- `NodeManifest::id` 风格的 `manifest_node_id` 引用。
- GraphSerializer JSON 保存/加载。
- nlohmann ADL：`nlohmann::json j = graph` 与 `j.get<Graph>()`。
- 结构化校验诊断，包含 node、pin、field_path、suggestion。

## 4. 测试覆盖

新增测试覆盖：

- 节点、Pin、边的增删查。
- GraphSerializer round-trip。
- nlohmann ADL round-trip。
- adapter/mapping/UI metadata 保留。
- sonar mock expression graph 通过校验。
- 重复 node id 与悬空边诊断。
- edge kind 与 Pin kind 不匹配诊断。

## 5. 验证结果

已执行：

```powershell
cmake -S . -B build
cmake --build build --config Debug
ctest --test-dir build -C Debug -R "test_blueprint_graph|test_schema_contract|test_plugin_manifest|test_namespace_structure" --output-on-failure
ctest --test-dir build -C Debug --output-on-failure
Get-Content examples\workflows\sonar_mock_workflow.json -Raw | ConvertFrom-Json | Out-Null
ctest --test-dir build -C Debug -R "test_blueprint_graph" --output-on-failure
```

结果：

- Configure：通过。
- Build Debug：通过。
- M03/M02 相关测试：4/4 通过。
- 全量 CTest：35/35 通过。
- 示例 workflow JSON 解析：通过。
- 示例补齐后 M03 测试复跑：1/1 通过。

## 6. 后续建议

M04 Pin Type System 可以直接消费本次字段：

- `schema_id`
- `contract_version`
- `type_id`
- `adapter_id`
- `dataset_mapping_id`

M05 Graph Compiler 后续应将 Graph + Manifest + Schema + PinType 编译为 `ExecutionPlan v0`，并把 Graph 校验诊断继续扩展为类型、单位、能力、adapter/mapping 校验诊断。
