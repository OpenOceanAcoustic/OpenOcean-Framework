# Structured Runtime / Compiler：实现与静态证据

状态：Implementing（职责实现及静态检查完成；运行测试暂缓，未标记 Verified）。

## 范围与所有权

本工作包在独立 worktree `worktrees/structured-runtime`、分支 `feat/structured-runtime` 实施。保留 12 模块和统一 Runner；没有新增执行路径。Foundation 提供通用身份和有界解析；Contracts 提供 Endpoint、FieldPath 绑定；Identity 统一编译身份；Compiler 固定可执行路径；Runtime 拥有每次运行的数据、调用帧和状态；Observability 消费显式来源字段。Application/Product 与 Process/SDK 由对应工作包集成。

| 旧用法 | 当前内部用法 | 状态所有者 |
|---|---|---|
| node/pin/schema/type 字符串拼接 | DataAddress + Endpoint + ContextAddress | RunContext |
| plugin@version::manifest 字符串索引 | ExecutorKey 三个独立身份字段 | NodeExecutorRegistry / 执行适配器 |
| run/instance/state 拼接与前缀判断 | StateAddress、ContextAddress 分段祖先关系 | LanguageStateStore / 调用帧 |
| frame 前缀推断节点 | 显式 frame source ledger、source_node_id、frame_id | LanguageRuntime / DebugController |
| 每次激活 split 字段、解析映射参数 | 编译期准备 FieldPath、literal、argument_value | Compiler / Contracts |
| JSON 文本中转和手工 canonical 文本 | 对象 codec + 共享 typed-byte semantic feeder | Foundation / Identity |

## 实现事实

- Endpoint、ExecutorKey、DataAddress、StateAddress、LoopAddress、DebugBoundaryKey 已用于实际容器和查找；文本仅留在旧签名适配、线协议与诊断展示。
- FieldBinding 使用 segment array，区分字面点号键与数组索引；旧点路径只在准备期转换。编译器在验证前准备字段路径，重复绑定按 FieldPath 比较。Mapping literal 与数值参数同样在准备期解析，非法结构不带入每次激活。
- 激活输出一次构造全部 DataAddress 后原子发布。任一地址无效则不发布该激活的部分结果；注册锁内不新增回调或 I/O。
- 嵌套帧保存独立源节点映射、实例 ContextAddress 和 invocation，观察不再从拼接节点 ID 推导来源。Watch 用显式 storage node 地址读取本帧的值。
- 恢复检查 run 所有权、实例祖先关系、冻结 callable 声明的 state_id、frame source ledger；拒绝负数、耗尽和重复的 invocation counter。运行期递增同样检查溢出。
- Compiler、Runtime 共用 `identity::fingerprint_language_program`；定义表存储顺序规范化，控制与参数的语义顺序保留。Plan 指纹排除 editor revision / authoring digest，包含独立 asset_id / node_id 调用点和连接版本。
- Foundation `hashing::append_semantic_value` 采用类型标签、长度与规范字节序，Identity 只拥有领域/版本策略。FingerprintBuilder 使用同一个 feeder，消除 UINT64_MAX 与 -1 的实质碰撞；限制深度与节点数，失败不替换已有 JSON 参数。
- `io::read_text_file_bounded` 在读取时执行预算并探测多出的一个字节；Hybrid / Simulation checkpoint 不依赖读取前的 file_size 来控制内存。
- Schema 默认值走 Value 对象 codec；无效 Schema 文本明确报错。Trace 由 JSON 对象编码，保留既有线格式；未重新宣称其性能达标。通用二进制 Save/Preview 仍可消费原始 bytes，JSON 预览识别失败展示为 unparsed 及 decode_error，不据此伪造有效 JSON。

## 格式与兼容

| 格式 | 当前写入/恢复版本 | 旧数据处理 |
|---|---|---|
| 指纹身份 | `openocean.semantic_identity.v3` | 新缓存命名空间 `semantic_identity_v3` |
| Hybrid checkpoint | 5 | 旧版本明确拒绝执行恢复 |
| Language checkpoint | 2 | 旧版本明确拒绝执行恢复 |
| Simulation checkpoint | 3 | 因语言 StateAddress 格式变更，旧版本明确拒绝恢复 |
| RunSnapshot / Trace | 保留既有只读报告入口 | 不从报告反推旧检查点可恢复 |

FieldBinding 旧文本入口委托有界 JSON 解析和对象 codec；typed/legacy 同时提供且有歧义会拒绝。CompositeCallSite 和 PlanCallSite 的 `asset_id` 与局部 `node_id` 分开，由 Application / 包解析器写入，不再制造复合节点字符串。

## 静态检查与待执行回归

编译环境：Linux GCC 15.2、C++20、Debug、Werror；独立目录 `build/structured`。本次未执行 CTest、Catch2 二进制、Python 测试、浏览器 E2E、模型计算或压力测试。

- `python3 scripts/quality_gates/check_modules.py`：12 modules；0 ownership/dependency violations。
- `git diff --check`：通过。
- Compiler、Runtime、PluginExecution 和回归二进制的编译日志位于 `build/structured/compile-closure.log`；此前分步证据为 `compile-semantic.log`、`compile-bounded-reader.log`、`compile-language-regression.log`。这些是工作目录证据，不冒充 CI 或测试运行结果。
- 已补齐/迁移的用例覆盖：分隔符 ID 碰撞、Context 分段祖先关系、激活原子提交、字面点号/数组路径、JSON-looking 字符串、双表示拒绝、uint64 边界、嵌套源定位、checkpoint 旧版本/计数拒绝、定义存储顺序等价、有界文件读取。

允许的验收命令：`cmake --build build/structured --target openocean_compiler openocean_runtime openocean_plugin_execution test_blueprint_language_runtime test_fingerprint test_payload_contracts test_run_context test_execution_context test_simulation_checkpoint test_dag_executor test_debug_controller test_structured_json test_schema_contract test_builtin_nodes -j4`。该命令仅编译链接，不执行测试。

## 集成与未完成事项

- Application 准备阶段的 ExecutorKey 修复在本 worktree 临时应用了 Product 工作包提供的两处修改，用于跨模块编译；不计入本包提交，由 Product 正式提交覆盖。
- 编译可证明接口一致性，不能证明恢复、竞争、取消、缓存等价或性能正确。所有新增/修改回归仍为未运行；跨平台、浏览器和生产稳定性门禁继续暂缓。
- 根 CONTEXT、全局 AGENTS、最终共享 SDK / Product 组装以及插件解析器的调用身份 producer 由集成负责人统一收口；本证据不替代这些集成工作。
- 源码提交：`5bbbbbb`、`9c65471`、`805edc6`、`90eeb57`、`9b944f6`、`b9632ef`，以及包含本文的后续提交。共享前置提交按工作包来源集成，不重复宣称为本包成果。


## 候选清单复审补充

逐条审阅 structured-interface 扫描候选后，修复了两处不能登记为例外的问题：Hybrid loop checkpoint 的 items 改为 JSON 对象值，暂停/恢复不再 dump/parse；Simulation v3 checkpoint 采用共享 Identity 语义编码。另确认 stateful factory 仍按 manifest 名选择，已改成 ExecutorKey 三字段索引，Simulation 使用完整 plan node 身份查询；旧单 manifest 注册只保留为明确的兼容 fallback。Protocol worker producer 和 Application 的去重集合由集成负责人配套改为 typed key。双插件同名 stateful manifest 的回归已编写并仅编译。

`compile-stateful-identity.log` 记录 Runtime 与 Simulation/Language 回归目标编译；没有运行测试。候选清单将单个不透明 ID 的局部索引、文件/Payload 字节边界、展示属性和冻结标准格式分别说明，不将它们笼统宣称为“已全部类型化”。
