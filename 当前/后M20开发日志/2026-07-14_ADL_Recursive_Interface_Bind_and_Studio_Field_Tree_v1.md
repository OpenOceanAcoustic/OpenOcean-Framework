# ADL Recursive Interface Bind 与 Studio 字段树 v1

日期：2026-07-14
状态：Functionally Verified

## 目标

插件开发者只描述一次 C++ 类型结构，OpenOcean SDK 自动产出：

```text
ADL openocean_codec
-> Stable ABI 字段编码/解码
-> Canonical PayloadSchema 与 interface hash
-> APKG editor metadata
-> Studio 嵌套字段树
-> 叶子字段 socket 与未连接字段控件
```

开发者不手写字段深度，不维护第二份扁平 Schema，也不直接编写 APKG。

## 开发者接口

每个自定义类型通过 ADL 声明直接成员。SDK Schema Archive 遇到自定义对象时递归下钻；标准标量、字符串、数组、JSON 和 ArtifactDescriptor 作为叶子停止递归。

```cpp
template<class Archive>
void openocean_codec(Archive& ar, ReceiverRange& value) {
    ar.field("Start", value.Start);
    ar.field("End", value.End);
    ar.field("NRr", value.NRr);
}

template<class Archive>
void openocean_codec(Archive& ar, OobRequest& value) {
    SdkCodecFieldOptions options;
    options.display_name = "接收距离";
    options.importance = EditorFieldImportance::kPrimary;
    options.expansion = EditorGroupExpansion::kExpanded;
    ar.field("RecvRange", value.RecvRange, options);
}
```

生成叶子 `RecvRange.Start`、`RecvRange.End` 和 `RecvRange.NRr`；`RecvRange` 本身是结构组，不生成 socket。

`typed_payload_from_value()` 允许 binding 使用经过审计的样例对象生成字段默认值。该过程只遍历 ADL 描述，不执行插件算法。

## 编辑器策略

字段重要度为 `critical/primary/normal/advanced/hidden`。结构展开策略为 `expanded/collapsed/auto`；auto 下关键和主参数默认展开。

`groups/importance/expansion/display_name` 属于 APKG editor metadata，不参与 Stable ABI interface hash、ExecutionPlan 或 cache identity。字段路径、类型、required、shape 和 semantic tags 属于执行契约，其变化必须改变 interface hash。

## Studio 行为

- APKG `groups` 构成树骨架，字段 `editor.parent_path` 指向直接父组。
- 只有叶子字段生成 React Flow Handle。
- 未连接输入叶子显示 APKG 指定的 number/select/checkbox/json/array 控件。
- 上游连接仍以完整点路径写入 `edge.field_bindings`。
- 折叠状态只属于 UI，不写入 Blueprint execution digest。
- 旧 APKG 没有结构组时继续使用原 `group/visibility` 扁平分组。

## Stable ABI

Stable ABI v1 已支持点路径字段：编码时从嵌套 JSON 读取叶子，解码时重建原对象结构。空路径段、标量/对象前缀冲突和缺失 required 叶子均结构化失败。

数组 v1 仍作为整体叶子传输，不生成元素级 socket。大型数组继续使用 SharedArtifact，不进入卡片或 BlueprintDocument。

## OOB 示例迁移

OOB Compute `1.4.0` 使用 `typed_payload_from_value()`：

- `Box`、`RecvRange`、`RecvDepth`、`Angles` 使用 ADL 强类型递归。
- `freq`、`RunType` 标为 critical。
- `Angles` 标为 advanced/collapsed。
- 尚未稳定的 `Beam/Boundary/SSP/ReflCoef/SBP` 保持 JSON 整体叶子，避免 Framework 强行定义水声物理类型。

Official Builder 生成新版 `oob_compute.apkg`，插件工程仍只依赖复制出的 SDK bundle。

## 边界与后续

- v1 不自动展开数组元素、map、指针图、运行时多态或循环对象。
- JSON 叶子可由插件作者逐步替换为 ADL 类型，不要求一次重写全部领域模型。
- 物理转换仍使用显式 Adapter 插件；ADL 递归不执行单位换算或语义猜测。
- 后续应增加 Studio 组级搜索、仅显示已连接字段、卡片高度虚拟化，以及 SDK 对循环类型的编译期诊断。

## 验收

- SDK 单测覆盖嵌套 schema、默认值、envelope round-trip 和 editor groups。
- Studio 组件测试覆盖结构组、叶子 socket、hidden 和 advanced/collapsed。
- OOB 外部工程独立构建并通过 3/3 测试。
- Framework C++：101/101 通过。
- FastAPI Python：28 passed，1 个既有条件跳过。
- Studio：33/33 通过，生产构建通过。
- OOB 外部工程：3/3 通过，Official Builder 生成 OOB Compute `1.4.0` APKG。
- 真实 Chromium：安装 APKG、渲染 23 个叶子 socket、展开高级字段、运行 Compute -> SHD Writer 并导出真实 SHD，1/1 通过。
