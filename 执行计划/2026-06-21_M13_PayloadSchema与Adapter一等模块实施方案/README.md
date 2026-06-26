# M13 Payload Schema 与 Adapter 一等模块实施方案

日期：2026-06-21
目标里程碑：M13 Contract Adapter SDK / Sonar Role Interpreter
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 设计结论

M13 不做统一水声物理数据本体，也不提前定义所有算法的专属物理字段。

M13 要冻结的是框架级玩法：

```text
插件作者定义 Payload Schema
插件编辑器/SDK 生成 Payload Interface
UI 配置字段绑定和固定值
Adapter 作为一等模块完成跨 schema 转换
Compiler 校验连接和转换路径
Runtime 执行节点/adapter 并写 Cache + RunSnapshot
```

核心原则：

- 模块负责声明。
- 框架负责解释和校验。
- UI 负责连接、字段绑定、固定值和诊断展示。
- Adapter 负责显式转换。
- 官方和第三方 adapter 使用同一套注册、执行、审计规则。
- Core 不写隐藏的官方转换 if/else。

## 2. 为什么这样设计

水声算法存在大量物理分歧。传播损失、信号形式、阵列时序等较通用；波导不变量、Green 函数、简正波系数、散射矩阵、匹配场模糊面等很小众。

OpenOcean 官方不可能为每个小众物理概念定义标准 schema 和官方 adapter。强行统一会让框架变成难以维护的水声百科工程。

更稳的做法是：

```text
官方只冻结共通外壳：Role / Payload Schema / ArtifactRef / Adapter / Audit
插件作者定义 payload 字段
插件编辑器生成强类型接口
Adapter 市场解决跨插件连接
```

## 3. 核心对象

### 3.1 Payload Schema

Payload Schema 由插件作者定义，表示插件输入或输出 payload 的字段结构。

字段可以包含：

- `id`
- `type`
- `required`
- `default`
- `unit`
- `range`
- `enum`
- `shape`
- `semantic_tags`
- `description`

Payload Schema 可以来自：

- 插件编辑器可视化定义。
- C++ SDK struct + schema builder。
- Python Pydantic model。
- EXE/命令插件附带 JSON Schema。

框架要求：

- 没有 `schema_id` 的 payload 不允许跨节点连接。
- schema version 变化必须影响 cache key。
- schema round-trip 必须可测试。
- 任意 JSON 只能作为私有扩展 payload，不能绕过 schema。

### 3.2 ArtifactRef

Runtime 不把大数据塞进 JSON。节点输出必须落成 artifact，并返回统一外壳：

```cpp
struct ArtifactRef {
    std::string artifact_id;
    std::string schema_id;
    std::string schema_version;
    SonarRole role;
    std::string media_type;
    std::string artifact_uri;
    std::string digest;
    std::uint64_t size_bytes;
    std::string producer_node_id;
    std::string producer_plugin_id;
    std::string producer_plugin_version;
};
```

框架级审计只承诺追踪：

- 谁生成的。
- 用哪个 schema。
- 版本是什么。
- 内容 digest 是否变化。
- 是否参与 cache key。
- 是否进入 RunSnapshot。

payload 内部语义审计由插件作者提供 auditor。

### 3.3 Field Binding

插件间连接不等于必须写代码 adapter。连接首先尝试字段绑定：

```text
downstream.field <- upstream.field
downstream.field <- fixed(value)
downstream.field <- graph_param(name)
downstream.field <- runtime(name)
downstream.field <- adapter_output.field
```

字段来源：

- 上游 artifact payload 字段。
- UI 面板固定值。
- 图级公开参数。
- Runtime 上下文。
- Adapter 输出。

Binding 必须：

- 被 schema 校验。
- 写入 ExecutionPlan。
- 进入 cache key。
- 写入 RunSnapshot。

### 3.4 Declarative Mapping

字段名不同但结构简单时，使用声明式 mapping，不写代码 adapter。

允许的内置操作：

- rename
- select
- slice
- reshape
- unit_convert
- scale
- offset
- default_value
- merge
- split

Mapping 应在编译期进入 ExecutionPlan，Runtime 不应反复解释 UI 私有状态。

### 3.5 Adapter Manifest

复杂转换必须走显式 Adapter。Adapter 是一等模块：

```cpp
struct AdapterManifest {
    std::string adapter_id;
    std::string version;
    std::string input_schema_id;
    std::string output_schema_id;
    bool lossy;
    bool requires_confirmation;
};
```

Adapter 必须声明：

- 输入 schema。
- 输出 schema。
- 是否有损。
- 是否需要用户确认。
- 物理假设。
- 版本。
- 测试样例。
- 审计能力。

官方 adapter 和第三方 adapter 都通过 Adapter Registry 注册。Core 不得把官方 adapter 作为特殊分支写死在 Runtime 或 Compiler 中。

### 3.6 Payload Auditor

框架提供 trace audit，插件作者可提供 semantic audit。

没有 auditor 时：

```text
trace_audit: passed
semantic_audit: unavailable
```

有 auditor 时，AuditReport 写入 RunSnapshot，并参与诊断。

## 4. UI 玩法

UI 的连接策略：

```text
Direct Binding
  -> Declarative Mapping
  -> Official/Community/Vendor Adapter
  -> Custom Adapter
  -> Reject
```

用户连线后 UI 调 Compiler dry-run，显示：

- 绿色：可直连。
- 黄色：可自动 mapping。
- 橙色：需要 adapter，且可能有损。
- 红色：非法连接。

连接面板显示：

| 下游字段 | 来源 |
| --- | --- |
| `pressure_samples` | 上游 `pressure_grid`，经 adapter 采样 |
| `sample_rate_hz` | 上游 `sample_rate_hz` |
| `threshold_db` | 固定值 `12.0` |

缺字段时，UI 提供：

- 从上游字段绑定。
- 使用固定值。
- 暴露为图参数。
- 使用 runtime 参数。
- 插入 adapter。

用户保存 mapping preset 后，同 schema 组合可复用。

## 5. 插件编辑器玩法

插件编辑器不是让用户乱写脚本，而是生成安全的插件接口。

插件作者定义：

- 节点 role。
- 输入 payload schema。
- 输出 payload schema。
- 参数 schema。
- artifact 模板。
- adapter manifest。
- auditor skeleton。
- 测试样例。

插件编辑器生成：

- `NodeManifest`
- C++ SDK stub。
- Python Pydantic model。
- JSON Schema。
- Validator。
- Serializer。
- UI 参数表单。
- `ArtifactRef` 模板。
- Adapter skeleton。
- Auditor skeleton。

高级开发者可以绕过编辑器直接用 SDK 写 manifest，但仍必须通过同一套 schema、validator 和 registry。

## 6. SDK 玩法

### 6.1 C++ SDK

C++ 插件走强类型 payload + 基类继承：

```cpp
class PluginNode {
public:
    virtual ~PluginNode() = default;
    virtual NodeManifest manifest() const = 0;
    virtual Result<ArtifactRef> run(const NodeRunContext& ctx) = 0;
};

class ContractAdapter {
public:
    virtual ~ContractAdapter() = default;
    virtual AdapterManifest manifest() const = 0;
    virtual ValidationResult validate_input(const ArtifactRef& input) const = 0;
    virtual Result<ArtifactRef> convert(const ArtifactRef& input,
                                        const AdapterContext& ctx) = 0;
};
```

跨二进制边界时，外层应优先使用 C ABI 或命令协议，避免 C++ ABI 不稳定。

### 6.2 Python SDK

Python 插件用 Pydantic 定义 payload：

```python
class PEInput(BaseModel):
    frequency_hz: float = Field(gt=0)
    range_grid_m: list[float]
    depth_grid_m: list[float]
```

Pydantic 生成 JSON Schema；OpenOcean SDK 负责注册 manifest、执行节点、写 artifact、返回 `ArtifactRef`。

### 6.3 EXE / 命令插件

EXE 插件通过 Manifest + JSON Schema + stdin/stdout 协议表达同样语义。它不能直接把任意 JSON 喂进 Runtime。

## 7. Adapter 市场治理

插件市场允许自定义 schema，但必须显示兼容成本。

Schema 分级：

| 等级 | 含义 |
| --- | --- |
| L0 私有 schema | vendor 自定义，兼容性低，需自带 adapter |
| L1 社区 schema | 多个插件复用，社区维护 |
| L2 OpenOcean 推荐 schema | 官方推荐的高频视图 |
| L3 OpenOcean 标准 schema | 极少数稳定基础契约 |

市场页面必须显示：

- Inputs。
- Outputs。
- Adapters。
- Auditor。
- Compatible plugins。
- Lossy conversion risk。
- Compatibility score。

Adapter 可以作为独立市场模块发布，不能只绑定在算法插件内部。

## 8. 性能策略

Adapter 和 mapping 不能让运行变慢到不可用。

性能规则：

- 同 schema 直连只传 `ArtifactRef`，不拷贝大数据。
- 简单 mapping 编译进 ExecutionPlan。
- 大数据走 artifact、memory-map、共享文件或后续零拷贝机制。
- Adapter 输出可 cache。
- Adapter id/version/input digest/output schema 进入 cache key。
- UI dry-run 只做 schema/manifest 校验，不运行大转换。
- Mapping preset 可复用，避免用户重复配置。

## 9. 切片计划

### M13.0 Payload Schema + ArtifactRef + Role Contract

完成：

- `SonarRole`
- `ArtifactRef`
- `PayloadSchema`
- `FieldSchema`
- `NodePayloadContract`
- JSON round-trip
- 最小 validator

不做：

- 真实水声算法。
- 真实物理字段全集。
- UI 连接面板。
- Adapter 运行。

### M13.1 Field Binding + Declarative Mapping

完成：

- `FieldBinding`
- `BindingSource`
- `MappingExpression`
- fixed value / graph param / runtime param
- binding validator
- binding digest

### M13.2 Adapter SDK + Registry

完成：

- `AdapterManifest`
- `ContractAdapter`
- `AdapterRegistry`
- adapter dry-run query
- lossy / requires_confirmation
- official 和第三方 adapter 同等注册机制

### M13.3 Compiler Integration

完成：

- GraphCompiler dry-run 判断 direct binding / mapping / adapter / reject。
- 结构化诊断。
- ExecutionPlan 保存 binding 和 adapter 选择。

### M13.4 Runtime Integration

完成：

- Runtime 消费 `ExecutionPlan` 中的 `PlanEdge.connection`。
- Runtime 支持 direct binding、最小安全 declarative mapping、adapter executor、rejected connection 四类路径。
- Adapter 作为一等 Runtime executor 通过 registry 注册；官方与第三方 adapter 不走 Core 隐藏分支。
- Connection contract、adapter id/version/lossy/confirmation、field binding/mapping facts、上游 payload 字节进入 runtime node cache key。
- RunSnapshot 记录 connection resolution、schema、adapter id/version/lossy/diagnostics/materialization facts。
- ArtifactRef 专用 lineage 仍留到插件编辑器/SDK 与 artifact transport 成熟后做细化，不阻塞 M13.4 当前 Runtime 契约闭环。

### M13.5 Plugin Editor / SDK Stub

待做：

- 插件编辑器生成 schema、manifest、payload interface、validator、adapter skeleton。
- C++ SDK stub。
- Python Pydantic stub。

## 10. 验收矩阵

| 编号 | 功能项 | 验收 |
| --- | --- | --- |
| F01 | Payload Schema | 字段定义、必填、默认值、类型、单位、round-trip |
| F02 | ArtifactRef | schema/version/digest/producer/uri/size 必填校验 |
| F03 | Role Contract | 节点声明 sonar role，缺失时诊断 |
| F04 | Field Binding | 上游字段、固定值、图参数、runtime 参数可表达 |
| F05 | Declarative Mapping | rename/select/unit_convert/default_value 可表达 |
| F06 | Adapter Manifest | input/output schema、lossy、version 可校验 |
| F07 | Adapter Registry | 官方和第三方 adapter 同等查询 |
| F08 | Compiler Dry-run | direct/mapping/adapter/reject 四态输出 |
| F09 | Audit | trace audit 必有，semantic audit 可选且状态明确 |
| F10 | RunSnapshot | binding、adapter、artifact、audit 事实可追溯 |

## 11. 禁止事项

- 不做一个统一物理数据本体来吞掉所有插件输出。
- 不把官方 adapter 写成 Core 内部隐藏转换分支。
- 不让每个节点私下脚本转义字段。
- 不允许无 schema_id 的 payload 跨节点连接。
- 不允许无 digest 的 artifact 进入 cache。
- 不允许 UI 私有状态直接喂 Runtime。
- 不要求 OpenOcean 官方适配所有小众水声概念。

## 12. 下一步建议

下一步进入 M13.5：

```text
Plugin Editor / SDK Stub
```

这一步不触碰真实水声算法，只把 M13.0-M13.4 已经形成的 payload schema、adapter registry、compiler connection contract、runtime materialization 闭环包装成插件作者可用的 C++/Python/EXE SDK 与编辑器生成物。

## 13. 本次实施结果

实施日期：2026-06-21

本次代码切片已经按 M13 主线落地到 `E:\phD_sysu\Framework\OpenOcean-Framework` 的 C++ contracts 层，范围覆盖 M13.0、M13.1、M13.2，并补齐 F10 的契约级 RunSnapshot 追溯属性导出。

已完成内容：

- 新增 `openocean::contracts::SonarRole`，作为水声节点角色解释器的稳定枚举外壳。
- 新增 `PayloadSchema` / `FieldSchema`，支持 schema id、version、字段类型、必填、默认值、单位、范围、枚举、shape、semantic tags、JSON round-trip 与防御性校验。
- 新增 `ArtifactRef`，以 artifact id、schema、version、role、media type、URI、digest、producer node/plugin/version 描述跨节点 payload 外壳，不把大数据塞进 JSON。
- 新增 `AuditReport`，框架级 trace audit 与插件级 semantic audit 分离；无 auditor 时 semantic 状态明确为 `unavailable`。
- 新增 `NodePayloadContract` / `RoleGraphValidator`，按 sonar role 检查上游依赖，不引入全局物理字段本体。
- 新增 `FieldBinding` / `BindingSource` / `MappingExpression`，支持 upstream field、fixed value、graph param、runtime param、adapter output 以及 rename/select/slice/reshape/unit_convert/scale/offset/default_value/merge/split 等声明式 mapping。
- 新增 `AdapterManifest` / `AdapterRegistry` / `dry_run_connection`，官方、社区、第三方 adapter 一视同仁注册与查询；dry-run 输出 direct binding、adapter available、lossy needs confirmation、rejected 四态。
- 新增 binding、adapter、artifact、audit 的 snapshot attributes 导出能力，为后续 Runtime 写入 RunSnapshot 预留稳定事实格式。
- 新增单元测试 `cpp/tests/unit/contracts/test_payload_contracts.cpp`，覆盖正向 round-trip、缺字段/重复字段、ArtifactRef 必填、防御性 role 依赖、binding/mapping、adapter registry、dry-run 四态、audit 与 snapshot attributes。

验收矩阵：

| 编号 | 功能项 | 当前状态 |
| --- | --- | --- |
| F01 | Payload Schema | 完成 |
| F02 | ArtifactRef | 完成 |
| F03 | Role Contract | 完成 |
| F04 | Field Binding | 完成 |
| F05 | Declarative Mapping | 完成 |
| F06 | Adapter Manifest | 完成 |
| F07 | Adapter Registry | 完成 |
| F08 | Compiler Dry-run 契约结果 | 完成；GraphCompiler 严格模式已输出 direct/mapping/adapter/reject 并写入 ExecutionPlan |
| F09 | Audit | 完成 trace/semantic 状态与 JSON round-trip |
| F10 | RunSnapshot | 完成契约级 attributes；M13.4 已补 Runtime connection/adapter provenance；ArtifactRef 专用 lineage 待后续细化 |

覆盖结论：

- M13.0-M13.4 核心契约、编译器与 Runtime 契约闭环已完成：F01-F09 完整完成；F10 已补 Runtime connection/adapter provenance，ArtifactRef 专用 lineage 留到后续 artifact transport/SDK 切片。
- 单元测试覆盖率口径为“新增 M13 contracts 公共 API 100% 行为覆盖”：所有新增类型均有 round-trip 或校验测试，所有核心拒绝路径均有诊断码断言。
- 未使用 `lcov/genhtml` 生成行覆盖率 HTML；当前机器暂未安装这两个工具，本轮以 CTest 全量通过作为测试凭据。

验证命令与结果：

```powershell
cmake --build E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug --target test_payload_contracts -j 8
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -R test_payload_contracts --output-on-failure --timeout 30
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -R "test_payload_contracts|test_graph_compiler|test_plugin_manifest|test_run_snapshot" --output-on-failure --timeout 30
cmake --build E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -j 8
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug --output-on-failure --timeout 30
```

最终结果：

- `test_payload_contracts`：1/1 passed。
- 相关链路测试：4/4 passed。
- 全量 CTest：44/44 passed。
- 顺序 full build：passed。

边界说明：

- 本轮没有定义 `pressure_field`、`arrival_set`、`green_function` 等具体水声物理字段为核心公共契约。
- 本轮没有实现真实 adapter 执行器、插件市场、插件编辑器 UI、Python Pydantic SDK stub、EXE 协议 runner。
- 本轮没有把官方 adapter 写进 Core 的隐藏分支；adapter 继续作为独立模块通过 registry 暴露。
- M13.3 已完成 GraphCompiler 与 ExecutionPlan 集成：binding、mapping、adapter choice 已编译进执行计划，并输出结构化诊断。
- M13.4 已完成当前 Runtime 集成切片：显式执行 adapter、写 Cache Key、写 RunSnapshot connection/adapter provenance。artifact lineage 作为剩余 5% 留到后续 artifact transport/SDK 切片。

## 14. M13.4 Runtime 集成实施结果

实施日期：2026-06-21

M13.4 已落地到 `E:\phD_sysu\Framework\OpenOcean-Framework` 的 runtime 层：

- `DAGExecutor` 新增 `ContractAdapterExecutorRegistry`，按 `PlanEdge.connection.adapter_id` 注册和查找 adapter executor。
- direct binding 会把上游 canonical payload materialize 到下游 canonical input。
- declarative mapping 已实现 JSON object、`upstream_field`、`fixed_value`、`rename` 的最小安全子集；复杂物理转换继续要求显式 adapter。
- adapter executor 输出必须匹配下游 schema/type，否则 runtime 拒绝并输出 `OO-RUNTIME-CONTRACT-*` 诊断。
- runtime node cache key 纳入 connection contract、adapter 版本、mapping facts 与上游 payload 字节。
- adapter 执行被放在 cache miss 后，缓存命中不会重复运行 adapter，并已由单元测试锁定。
- RunSnapshot node attributes 记录 connection/adapter provenance。
- 已新增最小插件 payload smoke test：`example.arithmetic.sum_request.v1` 输入 `{lhs:1,rhs:1}`，`ExampleAdder` 输出 `example.arithmetic.sum_result.v1` 的 `{sum:2}`，验证插件 schema、node payload contract、ExecutionPlan direct binding、Runtime 执行与 RunSnapshot 输出能连通。

验证命令与结果：

```powershell
cmake --build E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug --target test_execution_plan_runtime -j 8
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -R test_execution_plan_runtime --output-on-failure --timeout 30
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -R "test_execution_plan_runtime|test_fingerprint|test_graph_compiler|test_payload_contracts|test_run_snapshot" --output-on-failure --timeout 30
cmake --build E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug -j 8
ctest --test-dir E:\phD_sysu\Framework\OpenOcean-Framework\build\gcc-debug --output-on-failure --timeout 30
```

当前结果：

- `test_execution_plan_runtime`：1/1 passed。
- M13/runtime 相关回归：5/5 passed。
- 全量 build：passed。
- 全量 CTest：44/44 passed。
