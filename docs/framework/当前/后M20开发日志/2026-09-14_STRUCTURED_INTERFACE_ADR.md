# ADR：结构化值、路径、身份与兼容边界

状态：实施；执行测试按用户要求暂缓。适用于 Framework 所有模块及 Domain-Marine 桥接，不修改独立模型源码。影响全部领域的基础设施接口；公共声场/海洋描述、单位含义、模型能力及原始包摘要不因内部重构改变。

## 所有权

| 模块 | 拥有的结构 | 边界文本 |
|---|---|---|
| Foundation | 有界 JSON、YAML、FieldPath、值树、Digest 字节与算法标识 | JSON/YAML 文件、旧 from_json 包装 |
| Contracts | 不同标签的 Identifier、Endpoint、PackageVersionKey、SemVer/Requirement、对象 codec | 旧资产/SDK DTO、原始契约描述 |
| Identity | 类型标签、长度、排序对象键的规范化语义编码 | 版本化摘要表现形式 |
| Compiler / Runtime | 已解析字段路径、Executor/Data/State/Loop 地址、调用来源 | 兼容作者点路径、checkpoint 容器 |
| Process / Plugin Execution | 结构化 worker key、参数模板、Request 和租约 | NDJSON、OS argv/env、外部模型 API |
| Application / Service / Studio | 明确请求、文档快照、revision、对象端点和表单状态 | REST/AppHost/持久化 DTO、用户编辑文本 |
| Marine | 显式模型枚举和处理器、Options、ResourceGrant | FieldCase 最终 API 和文件导入 |

路径段数组中 `"0"` 是对象键，`0` 是数组索引；`["a.b"]` 不等同 `["a","b"]`。旧点路径只在显式兼容层解析，再由 schema 判定数组索引。失败赋值使用暂存提交，不留下部分改动。

包版本、节点、引脚、会话和运行身份不可因字符串相同而互换。复合包调用、变量实例和数据存储不依赖日志字符串的前缀或分隔符拆解。公开 AssetId 继续使用现有实现。

Command 参数编译为 LiteralArgument、StagingReference、InputReference 的带标签片段，真实 argv 只在启动边界渲染。输入字符串中的占位符保持普通数据。暂存文件引用涵盖受管文件输入/输出；不会按任意外部 URI 自动读取或插入适配。

## 兼容和身份

外部合法文本通过旧包装/DTO 读入，新内部调用使用对象。无效 JSON、非法摘要及未知单位不再被零值或默认坐标掩盖；C++ 需要重新编译，历史预编译 ABI 不承诺兼容。

`semantic_identity.v3` 使用新缓存空间；Hybrid checkpoint v5、Language checkpoint v2。Simulation checkpoint 也因结构化 StateAddress 升至 v3，旧格式显式拒绝恢复。旧 Snapshot 保留报告读取；新执行不得猜测旧地址。公共领域描述和原始文件摘要规则保持，不借此重新锁定既有插件。

## 编译与运行证据

模块清单与所有权门禁覆盖新增头和实现；回归文件只做语法/编译检查。Linux 编译、TypeScript 类型、Python 语法、SDK 仓外消费及静态审计记录见集成证据索引。没有执行 CTest、pytest、浏览器 E2E、压力或 Windows 生产验收。性能、竞态、资源清理及数值运行仍需后续实际验证。
