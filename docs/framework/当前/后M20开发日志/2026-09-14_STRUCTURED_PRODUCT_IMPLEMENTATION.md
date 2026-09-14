# 结构化产品接口实现与静态交接

状态：Implemented / 静态检查；测试、E2E、压力测试均未执行。不标记 Verified 或 Production Closed。

## 状态与职责

- Blueprint Graph、BlueprintDocument、BlueprintAsset 具有直接值编解码。Project journal/recovery 内部消费对象；文件边界统一有界读取/JSON 解码。
- Engine SessionService 使用 SessionId 注册键，SessionEdit 持有强类型身份和独立文档副本；RunService 使用 RunId 注册键。公开字符串入口为兼容查询边界，非法身份不能注册或访问对象。
- 复合插件检查内部使用 BlueprintAsset 对象；旧 asset_documents 文本映射只在公开兼容门面构建。依赖 DFS、访问状态和构建锁使用 PackageVersionKey。
- AppHost 的 CommandRequest 在分派前根据关闭的字段类型清单转换标量、FieldPath 和 NodeTemplateReference。业务处理器不再接收原始 JSON 请求字典。保留 JSON 的槽位仅是声明的 Graph/Asset/Language/Transaction/GraphPatch、调试配置集合和插件私有 value/payload；随后交给领域 codec/Engine 请求对象。
- 新旧 graph/document、字段路径、模板引用同时提供时拒绝。旧 Graph/Document 字符串和 dot-path 只由兼容边界解析。新模板选择使用 plugin_id、plugin_version、manifest_node_id、target_asset_id 元组；旧 template_id 仅允许唯一目录匹配。
- Service 拥有图/文档对象副本，不在服务间传递序列化图。HTTP 与 AppHost 入站采用重复键/非有限值检查和深度/字节预算；HTTP 先限制流读取。保存状态 v1 在完整解码后原子迁移至 v2，失败保留旧文件。
- Studio 通过不透明 HandleRegistry 解析端口，字段路径为 string/number 段数组；不同注册表代际不能复用旧 handle。编辑文本、已提交值、错误分离；非法 JSON/数值不会作为字符串提交。资产切换继续使用独立 revision/AuthoringQueue/RequestScope，运行观察按 run_id 拒绝旧响应。

## 明确保留的边界

- 文件、NDJSON、HTTP、既有 Runtime DataPayload/SimulationEvent 字节接口需要编码。UI 报告、JSON 编辑器文本需要显示序列化；这些不是内部对象往返。
- 旧响应 graph_json、blueprint_document_json、content 仅属于公开兼容 DTO。旧模板字符串、依赖图 root 的 `id@version` 为显式兼容适配，歧义拒绝；新选择使用组件对象。
- 作者图的 JSON 成员名、单图节点表、Schema/Type 查询和编辑元数据仍有字符串键，严格按单个不透明成员标识处理；不构造运行、帧或复合执行身份。
- RequestScope 与后端 revision 的并发行为、本轮增加的恢复/错误场景尚未执行测试。静态检查不能证明运行稳定性。

## 本轮静态证据

- 独立构建目录 `build/structured`，Debug，`OPENOCEAN_BUILD_TESTS=OFF`；`cmake --build build/structured --target openocean_app_host -j 4` 完成编译和链接，日志 `build/structured-native.log`。
- `studio/node_modules/.bin/tsc --noEmit --project studio/tsconfig.json` 通过。
- `build/.venv/bin/python scripts/sync_openapi.py` 生成 Service/Studio OpenAPI、API 类型及分发锁。
- 修改 Python 源码 AST 编译检查通过；12 模块归属/依赖检查与 G3 边界检查通过。
- 新增 BlueprintDocument、GraphPatch、AppHost C++ 回归翻译单元完成 `-fsyntax-only -Wall -Wextra -Werror`；未执行用例。
- Service 新增 DTO 双表示拒绝、literal key/index、对象副本、保存状态原子迁移、能力拒绝、HTTP 重复键及模板引用回归；Studio 新增路径/注册表代际/原型隔离/输入错误隔离回归。全部未执行。

最终逐行候选审计由集成负责人并入根 `audit/structured-interfaces.json`。工作包临时交接 `/tmp/product-reviewed-ledger.json` 标注每一候选的职责、编码边界、明确保留原因和证据。

## 数值与 JSON 编辑器补充

Service 的标准 JSON number hooks 拒绝 64-bit 整数越界、非有限浮点数和非零词法值下溢为零；对象复制同时检查祖先环、Unicode、结构和 UTF-8 字节预算。Studio 沿用已有 YAML 库解析原始 JSON subset 检查重复键和浮点下溢，不开放 YAML 扩展语法；JSON 编辑器及 HTTP 请求编码前拒绝不安全整数、非有限值、非法 Unicode 和循环对象。正零与负零按统一身份语义等同，编码时允许规范为零。前端精确编辑仅支持 JavaScript 可安全表示的数值范围，不能把任意 int64/uint64 数值编辑宣称为无损。相关新回归通过类型/语法检查，但未执行。
