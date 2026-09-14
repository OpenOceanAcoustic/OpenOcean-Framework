# 全局字符串接口审计与结构化改造：集成证据

状态：实现与静态审计完成；工作包仍为 Implementing。测试、浏览器 E2E、基准、压力和生产验收按用户要求未运行；Verified=false，Production Closed=false。编译不能证明竞态、取消、恢复或模型数值正确性。

范围是 Framework 的 12 个 C++ 模块、SDK、AppHost、Service、Studio、Distribution 和兄弟 Domain-Marine 库及其桥接。未修改独立 Field-Core、RayMode 或 PE 模型源码。保留 Core／Service／Studio／Distribution 四层职责，没有新增执行器或绕过 Runner。领域公共描述、单位/坐标语义、模型能力和原始包摘要规则保持原样。

## 实现与所有权

| 所有者 | 当前接口和职责 |
|---|---|
| Foundation | nlohmann SAX 有界 JSON、yaml-cpp 节点事件转换、对象 codec、FieldPath、ParameterSet 值树、有界文件读取 |
| Contracts | 分类型 Identifier/Endpoint、PackageVersionKey、唯一 SemVer/VersionRequirement、结构化字段默认值和绑定 |
| Identity | 规范化语义字节、v3 执行/缓存身份；SDK Python 复用相同字节文法，显式 SHA-256 算法标签 |
| Compiler / Runtime | 准备期解析字段路径，Executor/Data/State/Loop/DebugBoundary 结构化键，实例路径和调用资产分字段，结构化循环/恢复状态 |
| Process / Plugin Execution | 池键语义摘要、对象 worker request、Command 带标签参数片段、对象 Artifact/envelope；进程树和租约仍由 Process 管理 |
| SDK / Package | 校验过的 body/spec/default/metadata 对象贯穿构建、归档和安装；旧字符串字段只在明确兼容入口读入 |
| Application / Service | 类型化 AppHost CommandRequest、模板引用和会话/运行注册表；文档快照拥有独立对象，双表示拒绝，持久化旧版本适配 |
| Studio | FieldPath、端点/handle/插件选择注册表；输入文本、合法值、错误分离；自动连接仍由后端事务验证 |
| Marine | 显式节点处理器、Model/Options/ResourceGrant/Request；最终 Field-Core 外部文本 API 处编解码 |

API 转换使用 Result/Status；需要生命周期的对象拥有状态；不是把所有字符串替换成动态 JSON。OS 路径/环境、协议名称、日志、单个不透明兼容键及旧 Snapshot 文本属性仍有必要，逐项理由在审计账本。

## 已确认问题、修复与待执行回归

以下严重程度描述原始触发路径的影响，不代表已取得运行验证。

| 编号/程度 | 原触发与影响 | 修复和回归位置 |
|---|---|---|
| S01 高 | Quantity/GeoPoint/Coordinate/Tensor 子串解析或默认值掩盖非法输入、丢 UTM 参数 | 对象 codec、Result 入口、旧包装明确失败；`test_structured_core.cpp` |
| S02 高 | 重复 JSON 键、超深/超大、整数溢出或浮点下溢被覆盖/转换 | Foundation SAX；Service/SDK 标准 JSON hooks；`test_structured_json.cpp`、`test_json_boundary.py`、`test_structured_boundaries.py` |
| S03 高 | YAML 引号语义丢失、重复键/别名环/展开超限 | yaml-cpp 事件转换和标签检查；`test_structured_json.cpp` |
| S04 高 | ParameterSet 把对象写为字符串，thread_local 查询覆盖前次结果 | 嵌套值树、独立复制、拥有值的查询；`test_parameter_set_defensive.cpp`、`test_field_path.cpp` |
| S05 高 | 分隔符身份/前缀归属使嵌套节点、运行状态或池身份混淆 | typed keys、ContextAddress 分段、Identity 编码；`test_identifiers.cpp`、Runtime/context/Process 回归 |
| S06 高 | 相同 manifest 节点名跨插件注册 stateful 工厂冲突 | Factory、Simulation lookup、Engine 去重和 Protocol 注册统一完整 ExecutorKey；`test_simulation_runtime.cpp` |
| S07 高 | 字面字段 `a.b` 和路径 `a → b` 的接口身份相同 | 显式路径进入 canonical ABI schema；旧等价路径保留原编码；`test_sdk_structured_codecs.cpp` |
| S08 高 | 图边解析失败被跳过，非法 binding 消失 | Edge 对象 codec 传播错误并拒绝非数组容器；`test_blueprint_graph.cpp` |
| S09 中 | Command 多处字符串模板替换和动态再解释 | 单一旧语法准备器、Literal/Input/Staging variant、有限 argv；`test_command_runtime.cpp` |
| S10 高 | 内部 body/spec/payload 双表示和重复解析使新旧实现不一致 | SDK、Process、Python、AppHost、Service 对象主链及互斥 DTO；对应 SDK/worker/AppHost/Service 回归 |
| S11 高 | Service/UI 数字或 JSON 编辑失败静默变值 | 保留错误文本；重复键、下溢、不安全整数、无效 Unicode 和对象环拒绝；`jsonInput.test.ts`、`ValidatedFieldInput.test.tsx` |
| S12 中 | package metadata 无界读取、哈希后重读文件有不一致窗口 | 默认 16 MiB metadata、显式 64 MiB composite / 2 GiB runtime/aggregate 上限，对留存字节验摘要；`test_sdk_toolchain.cpp` |
| S13 高 | checkpoint 旧地址被误解释；循环 items 和嵌套观测内部 dump/parse | Hybrid5、Language2、Simulation3，旧恢复拒绝，对象状态提交；Runtime/checkpoint 回归 |
| S14 中 | Marine 名称前后缀推断或默认模型分支掩盖未知处理器 | 不可变精确 registry 和枚举、具名 Request/Options；Domain `tests/test_structured_worker.py` |
| S15 中 | 强类型键构造在 noexcept 查找路径抛出可能 terminate | 兼容入口拒绝空/NUL/部分身份，有分配查找不承诺 noexcept；Runtime/Simulation 负向回归 |

## 静态检查与构建

可追溯日志保留在本工作环境；它们是构建产物，不是跨平台认证。最终源代码锚点和汇总见根 CONTEXT。

| 检查 | 命令/证据 | 结论 |
|---|---|---|
| Linux GCC C++20/Werror | `cmake --build build/decouple-integration --target openocean_app_host openocean_plugin_builder openocean_plugin_installer openocean_sdk_bundle -j4`；`build/structured-evidence/native-build.log` | 编译链接与 SDK 输出完成 |
| 模块/依赖 | `python3 scripts/quality_gates/check_modules.py`；`run_boundary_check.py --cpp-dir cpp` | 12 模块，无归属、依赖或边界违规 |
| C++ 格式 | clang-format 18 对基线以来改动 C++ 文件 `--dry-run --Werror` | 212 文件，只检查本轮变更范围 |
| 候选账本 | `python3 scripts/quality_gates/check_structured_interfaces.py --marine ../OpenOcean-Framework-Domain-Marine` | 549 + 22 源文件，651 个当前命中全部登记；无未分类/陈旧项 |
| Python | `python3 -m compileall -q service/openocean_service service/tests sdk/python scripts/quality_gates` | 语法编译；未 import/运行测试 |
| Studio | `npm run build` | tsc 和 Vite 构建；现有大 chunk 提示保留 |
| OpenAPI | `service/scripts/export_openapi.py --check` 与 Studio lock 检查 | 新字段和兼容 DTO 的生成契约同步 |
| C++ 回归源码 | 工作包 build 目标及根 `-fsyntax-only`，见各包记录 | 已编译的目标不等于运行通过；不宣称所有历史测试完成重编译 |
| Domain/SDK 仓外消费 | `cmake --build build/cpp-consumer -j3`，`build/add-subdirectory-consumer` 工程 | 公共类型示例和 Blueprint exporter 编译链接，未执行示例 |
| Domain native | `cmake --build build/native314 --target _fieldcore_executor -j2` | CPython3.14 模块编译；未执行求解器 |
| Domain APKG | `tools/build_packages.py` 后正式 `openocean_plugin_builder build` | sources/Bellhop2D/RAM 三包重建；不等于安装/运行验收 |

工作包原始记录：[Foundation](2026-09-14_STRUCTURED_FOUNDATION.md)、[SDK](2026-09-14_STRUCTURED_SDK_AUDIT.md)、[Runtime](2026-09-14_STRUCTURED_RUNTIME.md)、[Product](2026-09-14_STRUCTURED_PRODUCT_IMPLEMENTATION.md)。新增及修改回归均保持 **未运行**。没有新增覆盖率、sanitizer、Trace 性能或稳定性数字。

## 审计门禁的范围和限制

`audit/structured-interfaces.json` 保存当前候选代码、路径、出现次数、分类、所有者、理由和证据，历史替换项保留为 replaced。门禁对新代码、改写或新增重复位置失败，不提供自动放行选项。扫描涵盖 C++、Python、TS/JS/MJS/CJS 和 native FFI JSON 入口；第三方、生成代码和测试用例不计入产品候选。扫描是启发式文本发现，逐项审阅补充上下文，不宣称形式证明所有字符串安全。

剩余例外包括公开兼容 DTO 的单 ID map、固定 Snapshot 属性、OS 名称以及证据工具的标准 JSON 文件。它们没有被冒充成强类型运行注册表。前端 JSON 数字编辑限于 JavaScript 安全表示范围；大整数/大型数值数据应通过有明确类型的契约或 Artifact，不能用浏览器 Number 静默改值。

生产风险继续见 CONTEXT：并发/取消/清理、安装跨进程崩溃原子性、历史状态内存、Windows、覆盖率和 Trace 历史性能缺口均未因本次静态改造关闭。未进行远端推送或归档操作。
