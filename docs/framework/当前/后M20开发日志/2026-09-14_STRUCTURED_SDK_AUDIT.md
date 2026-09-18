# SDK / Plugin Package / Distribution 结构化接口审计

状态：Implemented；编译与静态审计证据；测试暂缓／未运行。不得据此标记 Verified 或 Production Closed。

## 实施范围

本记录对应 `2076b78`（SDK、Artifact、Stable ABI 对象链路）、`fb2fc5e`（PackageVersionKey）和 `0d7d275`（包元数据、默认值、绑定路径、安装依赖身份）。基础有界解析使用 Foundation 的统一 JSON/YAML 入口；SemVer 使用 Contracts 唯一实现，SDK 旧名称仅作委托。

| 候选位置 | 分类与实际处理 |
|---|---|
| SDK typed payload、CppModelPluginDefinition | 主接口接收 JSON 对象；文本只在旧入口解析一次。保留 uint64；拒绝非有限数和越界窄化。 |
| Stable ABI schema/payload/envelope | 新增对象 codec；保留 canonical schema 字段顺序。二进制内 JSON 字段的文本编码属于 wire 边界，不是内部中转。 |
| ArtifactRef / ArtifactDescriptor | 新增对象 codec，SDK、wire 与 C++ worker 直接传对象；外部文本 wrapper 委托有界解析。 |
| C++ model worker | NDJSON 是真实文本边界；读取换行前限制大小，拒绝重复键，不删除输入中的 CR 修复字节；响应只在发送时编码。 |
| PluginSdkPackage / PluginStubDescriptor | package_spec、body 是对象主字段；旧字符串入口与对象互斥。构建、示例、工具和代码生成链路不再写入后重新解析字符串。 |
| EditorFieldSpec / FieldSchema 默认值 | default_value_object 保留字面字符串。旧 raw-string 默认值仅由明确兼容适配处理；非法双重表示拒绝。语义相等比较解析后的默认值。 |
| CompositePublicPortBinding | path 为 FieldPath 段数组；旧 field_path 只在边界适配。v1/v2 输出仅能转换可表达的旧点路径，拒绝含字面点或索引的不可表达路径。 |
| PackageSpec v3 | structured_values.v1 显式能力保护；不声明却携带新默认值或路径的输入拒绝；未知能力拒绝。v1/v2 序列化明确转换旧字段。 |
| contract package catalog、composite build、install DFS | PackageVersionKey 保存两个强类型分量，不再依赖拼接、前缀查找或分隔符排序。旧 catalog key 只在读写边界适配，无法无损表达的旧 key 拒绝。 |
| PluginManifest / sdk_inspection / sdk_install | 对象 codec 与有界文本入口；类型错误转 Result；非法文件索引项拒绝。安装阶段 manifest 读取/解析失败触发既有回滚，不能以空对象继续。 |
| SDK Python 模型、Artifact、描述加载 | 共用 json_boundary.parse_json / copy_json。对象复制不再 JSON stringify/parse；拒绝重复键、超深、超量、非有限数、整数溢出、非字符串键和循环引用。 |
| SDK 生成器 | descriptor 与默认值生成 C++ 对象构造表达式；C++ 字符串字面量转义仍是源码输出边界。contracts.lock.json 输出仍是文件边界。 |
| Distribution E2E | 剩余 JSON.parse 是测试中的 API content 文本解码；JSON.stringify 是日志、断言或附件编码。不是产品内部中转；本轮未执行 E2E。 |
| Application 所有权：runtime_resolver / sdk_runtime_example / certification | 扫描命中已交集成负责人迁移，本工作包不覆盖。certification 的报告 UTF-8 修复编码属于显式报告边界，需由其所有者记录最终处理。 |

## 边界与兼容

- 归档文件内容、GeneratedFile.content、签名或摘要覆盖的原始契约字节属于持久化/身份边界，不改写字节来冒充对象迁移。已锁定描述摘要不因重新排版变化。
- 不兼容的大版本必须使用明确不同的公共契约身份；安装目录与版本选择按结构化 package/version 处理。自动连线仍以已解析的精确 schema 为准。
- 纯 Python 标准 JSON 解码器之后检查节点/深度预算，捕获解码器 RecursionError；源字节预算在解码前执行。它不宣称 SAX 级逐事件分配限制。
- v3 默认值字段变更需要集成后的身份链与消费者同步；旧 v1/v2 输出由边界适配保留。FieldSchema 原有结构化 path 必须与本次默认值字段同时保留。
- 对象 codec 不承担文件内容真实性或模型物理意义验证；Artifact 文件/根路径校验仍由对应受管执行链完成。

## 证据与待执行验证

构建目录 `/tmp/oo-structured-foundation-build`，GCC 15.2 Debug，测试配置关闭。构建目标包括 PluginPackage 与 PluginBuilder；前一实现提交另完成 PluginExecution 编译。日志：

- `/tmp/oo-structured-sdk-compile.log`
- `/tmp/oo-structured-sdk-final-build.log`
- `/tmp/oo-structured-sdk-final-tests-compile.log`
- `/tmp/oo-structured-sdk-generated-compile.log`
- `/tmp/oo-structured-sdk-generator.log`

SDK 回归源码使用 `-fsyntax-only -Wall -Wextra -Werror -Wmissing-field-initializers` 编译；Python 使用 compileall；三份 Marine 描述生成 SDK 后执行仓外 C++ 语法编译。模块检查保持 12 模块、0 归属/依赖违规，diff whitespace 检查通过。

此独立 worktree 仅局部引入集成提交，语法编译时移除了一个在该局部基线不存在的 Runtime header 的未使用 include；该局部调整未提交，主树保留完整 Runtime 类型。主树还须完成自己的集成编译，不能将局部编译替代整产品证据。

新增/更新回归覆盖 uint64、非有限数、重复键、默认值字面字符串、双重表示、旧默认值语义相等、结构化包 key、能力拒绝、字面路径、wire 字段顺序与预算、Artifact 对象、Python 循环对象与复制隔离、生成 C++ 字面量。回归仅编译，**全部未运行**。安装故障、并发、取消和压力行为不因本记录而关闭；历史通过数字不适用于新实现。

## 候选逐项复核补充

最终候选复核的可合并清单为 `/tmp/sdk-reviewed-ledger.json`（144 项）和 `/tmp/sdk-extra-ledger.json`（29 项）；每项保留源扫描身份、代码、行位置、类别、归属及理由。不是按正则命中自动豁免：发现的内部中转先修复再分类。

追加实现：`90d82ed` 修复契约比较字符串化、SDK editor YAML 中转、认证 fixture payload 中转及 Stable ABI 私有点路径解析；`651e3b4` 将有不同语义的显式路径纳入接口摘要，旧等价路径保持原摘要；`e4a8099` 防止 arithmetic 示例非有限结果编码为 null；`257797f` 修复 Builder 仍读取已空置的 body_json，并改用对象接口。

`8fd7581` 明确流读取预算：普通元数据 16 MiB、复合资产 64 MiB、运行文件/归档 2 GiB，目录包检查累计保留的文件内容最多 2 GiB；元数据外层少量索引缓冲单独受限。预算按实际读取字节执行，不信任预先 stat。包检查对实际保留的同一份文件字节计算摘要，避免先计算摘要、再读取另一份内容。摘要辅助函数按块处理，旧格式摘要前缀及字节含义不变。

新增编译证据：`/tmp/sdk-ledger-build.log`、`/tmp/sdk-ledger-path-compile.log`、`/tmp/sdk-extra-compile.log`、`/tmp/sdk-builder-final-compile.log`、`/tmp/sdk-bounded-files-compile.log`、`/tmp/sdk-bounded-files-tests-compile.log`。Builder/Package/Storage 编译及新增回归语法编译通过；字面键路径、路径身份、fixture 对象、非有限算术输入和元数据超限用例均只编译，未执行。此记录不宣称对可变源目录提供整体原子快照，也不替代安装、并发与压力验证。
