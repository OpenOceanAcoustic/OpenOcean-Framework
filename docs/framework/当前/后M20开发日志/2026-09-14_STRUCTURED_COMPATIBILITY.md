# 结构化接口迁移与兼容边界

本轮保留合法 JSON/YAML/REST/插件声明的读入路径；内部对象 API 为新代码入口。C++ 必须重新编译，不承诺历史预编译 ABI。旧解析错误返回默认值的行为已取消。

| 原入口/用法 | 新调用 | 兼容说明 |
|---|---|---|
| Quantity/GeoPoint/Coordinate 的字符串 JSON | `parse_json` 返回 Result；对象使用 `to_json_object/from_json_object` | 旧 from_json 包装遇非法类型/字段/单位抛出明确错误；不得依赖 noexcept/默认坐标 |
| Tensor JSON | TensorDescriptor 元数据 codec | 描述形状、dtype、单位/坐标；不恢复原有数值。兼容分配有界零初始化存储，不宣称数据往返 |
| ParameterSet 子对象字符串、thread_local 查询 | 嵌套 ParameterSet；FieldPath read/assign，按值结果 | 普通 `"{...}"` 保持字符串。只有显式旧格式导入器转换嵌套字符串 |
| `plugin@version::node` executor key | `ExecutorKey::qualified(plugin, version, node)` | 旧字符串注册作为不透明 builtin ID，不猜测分隔符。代码依赖旧复合键时必须迁移 |
| `asset::node` / 分隔符路径 | Endpoint、ContextAddress、调用点 asset_id/node_id 分字段 | 显示串只用于显示；帧、状态和归属查找直接比较字段 |
| `field.path` | `FieldPath::from_json(["field","path"])`；字面含点字段 `["field.path"]` | 旧点路径只在兼容入口解析一次，由 schema 决定索引；无法唯一降级的段路径报迁移错误 |
| Command `arguments` 占位符 | `argument_templates`：literal、input(path)、input_file/output_file/staging_directory | 旧字符串模板准备期转换；同时提交两种表示拒绝。新格式声明 command.structured_arguments.v1 |
| PythonWorkerRequest.parameters_json | `.parameters = json_object` | 新旧表示互斥。对象查询使用 `.parameters`；NDJSON parameters 字段仍为对象 |
| ProcessRunRequest.payload_json | `.payload = json_value` | 旧请求得到旧文本 response；新内部请求使用 `.payload`。Simulation 提供 open_value/activate_value/restore_value/checkpoint_value |
| SDK body_json / package_spec_json / 字符串默认值 | body / package_spec / default_value_object | 旧字段仅在显式兼容 DTO 入口解析；新内部 writer 不再写旧字段 |
| 包依赖字符串键 | PackageVersionKey | 旧 catalog 文件 spelling 保留，但在边界校验并拆一次；不再按前缀找版本 |
| Domain `_fieldcore_executor.execute` 多个文本参数 | Request(Model, document, Options, ResourceGrant) | 私有 worker 与 native 必须同步重编译和打包；公共领域契约和独立模型源码不变 |

`Digest::parse_hex` 要求完整 64 位十六进制文本；旧 `from_hex` 对短值、无效字符和尾随字符报错。`ContentDigest` 明确算法；文件 SHA-256 和语义缓存摘要不能互相解释。

SemVer 由一套解析器提供，数字预发布标识按数值位数/字典序比较，稳定版高于预发布版；build metadata 不影响优先级，但精确锁仍保留完整版本身份。版本约束比较符内部为枚举。

缓存空间升级为 semantic_identity.v3；Hybrid checkpoint v5、Language v2、Simulation v3。旧 checkpoint 不恢复，旧 Snapshot 仍供只读报告。公共领域描述及原始包摘要不因本次内部重构重新生成或重锁。

大数组继续经 Artifact；这里没有增加任意 URI 自动读取、自动物理转换或第二条执行路径。JSON 默认 16 MiB/64 层，有既定更严入口时保留原限额；较大 checkpoint/协议入口显式声明有限预算。YAML 引号和字符串标签得到保留，别名环和展开超限拒绝。

所有新增回归在本轮仅编译/语法检查，测试、E2E 和压力执行暂缓。历史通过数字不能认证当前代码。

前端 JSON 数字编辑明确限定 JavaScript 安全表示范围，禁止静默截断 int64/uint64。JSON 文本编辑使用标准 JSON 语法及现有 YAML 库的原文节点检查，拒绝重复键和非零数值下溢；负零按 Identity 的零规范化保留等价语义。Service 标准解析器保持 signed/unsigned 64-bit 范围并拒绝非有限、下溢和重复键。

AppHost 的 command 名称在入口解析成 CommandKind，标量请求由 CommandRequest 的类型槽、FieldPath 和 TemplateReference 承载，只有领域 payload/graph/asset 仍是已校验对象。旧 template_id 经唯一匹配兼容适配；新调用传 `{plugin_id, plugin_version, manifest_node_id, target_asset_id}`，不拆显示名称。

Domain 新计算输入/结果来源用 SDK `semantic_digest` 的版本化语义编码和 `sha256:` 标签；模型输入/声场数值域分别为 `openocean.marine.model_input.v3`、`openocean.marine.field_content.v3`。它不等同 native XXH64 四通道缓存摘要，也不替代历史原始文件/包 SHA。
