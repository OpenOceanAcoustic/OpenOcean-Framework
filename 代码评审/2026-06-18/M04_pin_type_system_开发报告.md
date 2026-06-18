# M04 Pin Type System 开发报告

日期：2026-06-18  
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`  
文档依据：

- `当前/智能体工作包/C++模块/M04_cpp_pin_type_system.md`
- `执行计划/2026-06-18_防御性编程开发过程约束/README.md`

## 1. 开发结论

本次从 M03 的 JSON/表达层推进到 M04 的类型关系内核，完成最小可用 Pin Type System：

```text
PinType
  -> TypeRegistry
  -> TypeRelation
  -> ConversionRule
  -> TypeCheckResult + Diagnostic
```

该实现用于 M05 Graph Compiler 前置校验，能够在编译前拒绝错误连线，并输出可供 UI 高亮的结构化诊断。

## 2. 代码变更

新增公共契约：

- `cpp/include/openocean/types/pin_type.hpp`
- `cpp/include/openocean/types/type_registry.hpp`
- `cpp/include/openocean/types/type_relation.hpp`
- `cpp/include/openocean/types/conversion_rule.hpp`

新增实现：

- `cpp/src/types/pin_type.cpp`

新增测试：

- `cpp/tests/unit/types/test_pin_type_system.cpp`

## 3. 功能说明

M04 PinType 现在表达 canonical contract 维度：

- `id`
- `schema_id`
- `contract_version`
- `DomainRole`
- `PropagationProductType`
- provided / required `Capability`
- `SignalDomain`
- `CoherenceMode`
- `UnitConstraint`
- `coordinate_frame`
- `SamplingConstraint`

TypeRelation 支持检查：

- schema id 是否一致。
- contract version 是否一致。
- 上游 capability 是否满足下游 required capability。
- signal domain 是否匹配。
- unit constraint 是否匹配。
- coordinate frame 是否匹配。
- coherence mode 是否匹配。
- sampling constraint 是否匹配。

TypeRegistry 支持：

- 注册唯一 PinType。
- 防御性拒绝 malformed PinType。
- 注册 conversion rule。
- 根据 type id 检查连接。
- 对显式转换规则输出 conversion node requirement。

## 4. 防御性编程覆盖

本次新增的防御性检查：

- PinType 必须有稳定 `id`。
- PinType 必须有 `schema_id`。
- `contract_version` 必须大于 0。
- `DomainRole::kCustom` 被视为不可直接参与 canonical type 注册。
- required unit 必须声明 `unit_id`。
- 未注册 source/target type id 会输出诊断。
- duplicate type id 会被拒绝。
- capability、unit、coordinate、signal domain、sampling mismatch 均输出结构化 Diagnostic。

## 5. 测试覆盖

新增测试覆盖：

- malformed canonical contract 被拒绝。
- TypeRegistry 唯一注册与重复注册拒绝。
- identical canonical contract 可连接。
- pressure field 不能直接连接到要求 impulse response 的下游。
- unit / coordinate / signal domain / sampling mismatch 被拒绝。
- 显式 conversion rule 要求插入 conversion node。
- 未注册 type id 输出防御性诊断。

## 6. 验证结果

已执行：

```powershell
cmake -S . -B build
cmake --build build --config Debug
ctest --test-dir build -C Debug -R "test_pin_type_system" --output-on-failure
ctest --test-dir build -C Debug --output-on-failure --timeout 60
```

结果：

- Configure：通过。
- Build Debug：通过。
- M04 单测：1/1 通过。
- 全量 CTest：36/36 通过。

说明：

- 首次全量 CTest 被工具超时中断后留下 `test_thread_pool.exe` 残留进程；手动结束残留进程后，单独 `test_thread_pool` 通过，全量 CTest 加 `--timeout 60` 后通过。

## 7. 后续建议

M05 Graph Compiler 应直接复用：

- `TypeRegistry::check_connection`
- `TypeRelation::check`
- `TypeCheckResult`
- `ConversionRule`

下一步重点：

- 将 M03 Graph Pin 的 `type_id` 映射到 M04 `PinType::id`。
- 将 M02 Manifest capability 与 M04 PinType capability 对齐。
- 在 M05 中把 Graph 边逐条交给 TypeRegistry 校验，并将诊断回填到 node/pin/field_path。
