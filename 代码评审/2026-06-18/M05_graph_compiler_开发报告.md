# M05 Graph Compiler 开发报告

日期：2026-06-18  
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`  
文档依据：
- `当前/智能体工作包/C++模块/M05_cpp_graph_compiler.md`
- `代码评审/2026-06-18/M00-M04_被动声纳方程主线复审与agent思想钢印.md`
- `执行计划/2026-06-18_防御性编程开发过程约束/README.md`

## 1. 开发结论

本次将 M05 从空缺模块推进到可用的 Graph Compiler 内核，完成度按当前里程碑目标约 95%：

```text
Blueprint Graph
  -> Graph.validate()
  -> Pin contract validation
  -> Adapter / mapping validation
  -> Streaming contract validation
  -> M04 TypeRegistry / TypeRelation validation
  -> Sonar equation role-order validation
  -> Cycle detection + topological sort
  -> ExecutionPlan v0
```

关键变化是：Graph 不再只是 JSON 表达层，M04 PinType 也不再只是孤立库；M05 已经把二者接起来，并以完整被动声纳方程链路作为正向 golden workflow。

## 2. 代码变更

新增公共 API：

- `cpp/include/openocean/compiler/execution_plan.hpp`
- `cpp/include/openocean/compiler/graph_compiler.hpp`

新增实现：

- `cpp/src/compiler/execution_plan.cpp`
- `cpp/src/compiler/graph_compiler.cpp`

新增测试：

- `cpp/tests/unit/compiler/test_graph_compiler.cpp`

依赖并复用：

- M03 `openocean::blueprint::Graph/Node/Pin/Edge`
- M04 `openocean::types::TypeRegistry/TypeRelation/PinType`
- M00 `openocean::diagnostics::Diagnostic`

## 3. 功能范围

### 3.1 ExecutionPlan v0

`ExecutionPlan` 当前记录：

- `id`
- `graph_id`
- `version = 0`
- `PlanNode`
- `PlanEdge`
- `topological_order`

`PlanNode` 保留：

- `node_id`
- `manifest_node_id`
- `plugin_id`
- `contract_version`
- `adapter_id`
- `dataset_mapping_id`
- 输入/输出 `PlanPinContract`

`PlanPinContract` 保留：

- `pin_id`
- `schema_id`
- `contract_version`
- `type_id`
- `adapter_id`
- `dataset_mapping_id`

这满足复审要求：ExecutionPlan v0 不引用开发者 C++ 类型或 Python 类，只携带可审计的 canonical contract 引用。

### 3.2 编译期校验

本次实现的防御性校验：

- Graph 结构校验失败时拒绝编译，并保留 Blueprint 诊断。
- 数据 Pin 必须有 `schema_id`。
- 数据 Pin 必须有 `type_id`，用于映射 M04 PinType。
- Pin 和 Node 的 `contract_version` 必须大于 0。
- 外部输入模式 `offline_file/live_stream/tcp/udp/replay` 必须有 `adapter_id`。
- `offline_file/replay` 必须有 `dataset_mapping_id`。
- TCP/UDP/live source 必须声明 output/bidirectional streaming。
- live source 下游必须声明 input/bidirectional streaming。
- 数据边调用 `TypeRegistry::check_connection()`。
- capability 不满足时拒绝编译，例如 pressure field 不能连到 requires impulse response。
- 声纳方程角色顺序校验，例如 Detection/DT 不能冒充 Receiver 连到 Synthesis。
- data/exec cycle 均会被拓扑排序拒绝。

### 3.3 被动声纳方程正向链路

新增 M05 golden workflow：

```text
ManualSource.source
  -> RayPropagationMock.source
StaticEnvironment.environment
  -> RayPropagationMock.environment
RayPropagationMock.propagation_product(impulse_response)
  -> TimeDomainImpulseSynthesizer.propagation_product
AmbientNoiseMock.noise_field
  -> TimeDomainImpulseSynthesizer.noise_field
BoundaryReverberationMock.reverberation_field
  -> TimeDomainImpulseSynthesizer.reverberation_field
TowedArrayReceiver.receiver
  -> TimeDomainImpulseSynthesizer.receiver
TimeDomainImpulseSynthesizer.array_timeseries
  -> Beamformer.array_timeseries
Beamformer.doa_estimate
  -> ResultWriter.processing_result
```

该链路覆盖 Source/SL、Environment、Propagation/TL、Noise/NL、Reverberation/RL、Receiver/DI、Synthesis、Processing、Result Sink。

## 4. 测试覆盖

新增 `test_graph_compiler` 覆盖：

- 完整被动声纳方程契约链路可编译。
- `ExecutionPlan` JSON round-trip 不丢失语义。
- pressure field 不能连接到 requires impulse response 的合成节点。
- Receiver 被误标为 Detection/DT 时被领域角色顺序拒绝。
- data/exec cycle 拒绝生成 ExecutionPlan。
- offline file 输入缺少 `adapter_id` / `dataset_mapping_id` 被拒绝。
- TCP source 连接到非 streaming target 被拒绝。
- 未注册 PinType 输出 node/pin 精确诊断。
- Blueprint Graph 基础校验诊断被 Compiler 原样保留。

## 5. 验证结果

已执行：

```powershell
cmake --build build --config Debug
cmake --build build --config Debug --target test_graph_compiler
ctest --test-dir build -C Debug -R "test_graph_compiler" --output-on-failure --timeout 60
ctest --test-dir build -C Debug -R "test_blueprint_graph|test_plugin_manifest|test_schema_contract|test_pin_type_system|test_graph_compiler" --output-on-failure --timeout 60
ctest --test-dir build -C Debug --output-on-failure --timeout 60
```

结果：

- Build Debug：通过。
- M05 单测：1/1 通过。
- M02-M05 契约组合测试：5/5 通过。
- 全量 CTest：37/37 通过。

说明：

- 第一次全量 CTest 中 `test_thread_pool` 曾出现 60 秒超时；随后直接执行 `test_thread_pool.exe --order lex --success`，12 个可见用例全部通过；再通过 CTest 单独复跑 `test_thread_pool` 通过；最终全量 CTest 37/37 通过。未发现 M05 引入的并发回归。

## 6. 剩余 5% 风险

本次 M05 已完成核心编译内核，但以下内容建议在 M06/M10/M11 前继续补齐：

- Manifest Registry 尚未作为 Compiler 的强依赖接入，当前主要通过 Graph 节点字段和 PinType 校验完成。
- `PhysicalAssumption` 仍需扩展 model validity、uncertainty、Doppler、boundary condition 后再进入 Compiler 校验。
- 控制流/寻优循环目前只拒绝普通 cycle；M12 需要引入显式 Control node、停止条件、最大迭代次数和可取消机制。
- ExecutionPlan v0 尚未携带 cache fingerprint 与 RunSnapshot provenance 字段，这应由 M10/M11 承接。

## 7. 下一步建议

下一里程碑建议进入 M06 DAG Runtime 对接：

1. 让 Runtime 接收 M05 `ExecutionPlan`，而不是只接收测试用 `SimpleExecutionPlan`。
2. 保留当前 `SimpleExecutionPlan` 作为测试/兼容层，但新增适配器或正式执行计划入口。
3. 把 M05 诊断中的 node/pin/field_path 继续传递到 Runtime 事件与 RunSnapshot。
4. M10 Cache fingerprint 需要纳入 `graph_id`、`schema_id`、`type_id`、capability、adapter_id、dataset_mapping_id、physical_assumption。
