# M02 Schema / Plugin Manifest 开发报告

日期：2026-06-18  
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`  
文档依据：`执行计划/2026-06-18_M01收口与M02-M05契约骨架实施方案/README.md`  
开发范围：M02 Schema / Plugin Manifest 竖切；顺带修正 M00 ThreadPool 优先级测试的错误假设。

## 1. 开发结论

本次已完成 M02 的最小可用功能骨架：

```text
Schema / Field
  -> SchemaValidator
  -> SchemaRegistry
  -> PluginManifest / NodeManifest
  -> PluginManifestValidator
  -> PluginManifestRegistry
  -> mock sonar manifest
```

该竖切满足 2026-06-18 审查方案中的 S1 目标：新增 schema/plugin 声明契约，不接 Runtime，不加载真实插件；复用 M01 的 `core::DomainRole`、`core::Capability`、`core::SignalDomain`；错误输出结构化 `diagnostics::Diagnostic`。

## 2. 代码变更

新增 Schema 契约：

- `cpp/include/openocean/schema/field.hpp`
- `cpp/include/openocean/schema/schema.hpp`
- `cpp/include/openocean/schema/validator.hpp`
- `cpp/include/openocean/schema/registry.hpp`
- `cpp/src/schema/schema.cpp`
- `cpp/src/schema/validator.cpp`
- `cpp/src/schema/registry.cpp`

新增 Plugin Manifest 契约：

- `cpp/include/openocean/plugin/node_manifest.hpp`
- `cpp/include/openocean/plugin/manifest.hpp`
- `cpp/src/plugin/node_manifest.cpp`
- `cpp/src/plugin/manifest.cpp`

新增测试与示例：

- `cpp/tests/unit/schema/test_schema_contract.cpp`
- `cpp/tests/unit/plugin/test_plugin_manifest.cpp`
- `examples/manifests/sonar_mock_manifest.json`

顺带修正：

- `cpp/tests/unit/concurrency/test_thread_pool.cpp`

## 3. 功能说明

### 3.1 Schema

新增 `schema::Schema`、`schema::Field` 和 `schema::FieldType`，支持：

- 字段名、字段类型、必填、单位、描述、默认值。
- JSON round-trip。
- 按字段名查找。
- schema 自身校验：名称、版本、字段名、重复字段、字段类型。
- JSON 数据校验：必填字段缺失、字段类型不匹配。

所有校验错误输出 `diagnostics::Diagnostic`，并带 `field_path` 与 `suggestion`，供后续 UI/Compiler 定位。

### 3.2 Plugin Manifest

新增 `plugin::PluginManifest`、`plugin::NodeManifest`、`plugin::RuntimeRequirement`、`plugin::PhysicalAssumption`，支持：

- 插件 ID、名称、版本、ABI 版本。
- 节点 ID、显示名、DomainRole。
- 输入/输出 schema 名称。
- provided/required capabilities。
- input modes 与 streaming modes。
- 物理假设与有效频段/距离。
- manifest JSON round-trip。
- manifest registry 与 node 查找。

Capability 直接映射 M01 的 `core::Capability`，不会形成第二套能力词表。

### 3.3 Mock Manifest

新增 `examples/manifests/sonar_mock_manifest.json`，包含：

- `RayPropagationMock`：`DomainRole::Propagation`，提供 `arrivals` 与 `impulse_response`。
- `Beamformer`：`DomainRole::Processing`，要求 `array_timeseries`，提供 `doa_estimate`。

该示例将作为后续 M03/M04/M05 的声明输入。

## 4. 测试覆盖

新增 Schema 测试覆盖：

- Schema JSON round-trip。
- 合法 JSON 数据校验。
- required 字段缺失诊断。
- 字段类型不匹配诊断。
- SchemaRegistry 重复注册拒绝。
- 无效 schema 结构拒绝。

新增 Plugin 测试覆盖：

- mock manifest 解析。
- manifest JSON round-trip。
- 完整 manifest 通过校验。
- Propagation 节点缺少 physical assumption 被拒绝。
- 未知 capability 被诊断。
- PluginManifestRegistry 注册、重复注册拒绝、跨 manifest node 查找。

顺带修正 ThreadPool 测试：

- 原测试假设已运行的低优先级任务会被高优先级任务抢占。
- 实际线程池只保证等待队列优先级，不保证抢占。
- 修正后先用阻塞任务占住唯一 worker，再提交 low/high，释放后验证高优先级先出队。

## 5. 验证结果

已执行：

```powershell
cmake -S . -B build
cmake --build build --config Debug
ctest --test-dir build -C Debug -R "test_schema_contract|test_plugin_manifest" --output-on-failure
ctest --test-dir build -C Debug --output-on-failure
```

结果：

- Configure：通过。
- Build Debug：通过。
- M02 新增测试：2/2 通过。
- 全量 CTest：33/33 通过。

## 6. 架构边界

本次没有实现：

- 动态插件加载。
- Blueprint Graph。
- PinType 类型关系。
- GraphCompiler。
- Runtime 执行。
- Cache / RunSnapshot 接入。

这些应继续按 `2026-06-18_M01收口与M02-M05契约骨架实施方案` 推进。

## 7. 后续建议

下一步进入 M03 Blueprint Graph 时，建议直接复用本次输出：

- Graph Node 引用 `NodeManifest::id`。
- Graph Pin 引用 `input_schemas` / `output_schemas`。
- 后续 M04 用 `provided_capabilities` / `required_capabilities` 做能力约束。
- 后续 M05 用 `PluginManifest::version`、`abi_version`、schema 名称和 capability 作为 `ExecutionPlan v0` 与 cache fingerprint 输入。

进入 M04 前，需要人工评审本次 `NodeManifest` 中的 `PhysicalAssumption` 字段是否足够表达射线、简正波、PE 和 AI provider 的最小物理假设。
