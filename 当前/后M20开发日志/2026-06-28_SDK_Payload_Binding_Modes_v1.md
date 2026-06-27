# 2026-06-28 SDK Payload Binding Modes v1

## Status

已实现并完成 `test_sdk_toolchain` 定向验收，待提交。

## Summary

本切片解决 SDK 开发体验问题：插件作者不应该手搓 stable binary bytes，也不应该被迫把复杂算法对象拆成大量低级 `field(...)` 声明。

OpenOcean SDK 现在提供三档 payload 绑定方式：

```text
1. Field DSL
   适合简单参数、UI 表单、少量字段。

2. Typed Codec
   适合 C++ typed payload。开发者写 ADL openocean_codec，SDK 自动生成 schema、JSON view、PayloadEnvelope。

3. Opaque JSON / Artifact
   适合物理字段复杂、模型差异大、UI 暂时不需要完全理解的对象，或大型输出数据。
```

## Code Facts

新增/扩展公共 SDK API：

- `openocean::plugin::SdkCodecFieldOptions`
- `openocean::plugin::typed_payload<T>(schema_id, schema_version, description)`
- `openocean::plugin::typed_payload_to_json(value)`
- `openocean::plugin::make_typed_payload_envelope(schema, message_name, value)`
- `InterfaceBindBuilder::typed_payload<T>(...)`
- `openocean::plugin::opaque_json_payload(...)`
- `InterfaceBindBuilder::opaque_json_payload(...)`
- `openocean::plugin::artifact_payload(...)`
- `InterfaceBindBuilder::artifact_payload(...)`

测试覆盖：

- `cpp/tests/unit/plugin/test_sdk_toolchain.cpp`

## Typed Codec Usage

插件作者只声明哪些字段跨插件边界可见：

```cpp
namespace bellhop_plugin {

struct Environment {
    std::string model;
    std::vector<double> depths;
};

struct BellhopInput {
    std::string run_type;
    std::optional<double> frequency_hz;
    Environment environment;
    std::vector<double> receiver_ranges;
};

template <class Archive>
void openocean_codec(Archive& ar, Environment& value) {
    ar.field("model", value.model);
    ar.field("depths", value.depths);
}

template <class Archive>
void openocean_codec(Archive& ar, BellhopInput& value) {
    ar.field("run_type", value.run_type);
    ar.field("frequency_hz", value.frequency_hz);
    ar.field("environment", value.environment);
    ar.field("receiver_ranges", value.receiver_ranges);
}

}  // namespace bellhop_plugin
```

然后：

```cpp
auto package = interface_bind("openocean.acoustic.bellhop2d",
                              "Bellhop 2D",
                              "0.1.0")
    .typed_payload<bellhop_plugin::BellhopInput>(
        "openocean.bellhop2d.input.v1", "1")
    .build_package();
```

SDK 会生成：

- schema fields
- `interfaces/<schema_id>.json`
- `interface_hash`
- stable payload envelope

## Type Mapping v1

当前 C++ typed codec 映射：

| C++ type | SDK schema field |
| --- | --- |
| `std::string` / `std::string_view` | `string` |
| `bool` | `bool` |
| integral types | `int64` |
| floating point types | `float64` |
| `std::optional<T>` | inner type, `required=false` |
| `std::vector<float/double>` | `array<float64>` |
| nested codec struct | `json` field, recursively encoded |
| `ArtifactDescriptor` | `artifact_ref` |
| other complex JSON-like objects | `json` |

## Design Boundary

Typed codec 是 SDK 易用层，不是 ABI 本身。

跨进程、cache、snapshot、installer 仍然只认：

```text
PayloadEnvelope
  + openocean.stable_payload.v1 binary bytes
  + interface_hash
  + payload_digest
  + ArtifactDescriptor when large
```

本切片不做：

- 不开放 C++ in-process ABI。
- 不把 C++ 对象布局、STL ABI、编译器 ABI 暴露给插件边界。
- 不要求复杂水声对象全部拆字段。
- 不自动理解 Bellhop、声场、传播损失、格林函数等物理语义。
- 不把大型数组塞进 inline payload。

## Opaque Modes

复杂对象可以显式选择 opaque：

```cpp
interface_bind(...)
    .opaque_json_payload("openocean.bellhop2d.raw_input.v1",
                         "1",
                         "bellhop_payload");
```

大型输出或跨进程共享数据应选择 artifact：

```cpp
interface_bind(...)
    .artifact_payload("openocean.bellhop2d.pressure_field.v1",
                      "1",
                      "pressure_field");
```

这两种模式让 Core 只审计可序列化、版本、hash、digest、artifact descriptor，不强行审计插件私有物理字段。

## Acceptance

已执行：

```text
cmake --build --preset gcc-debug --target test_sdk_toolchain
ctest --preset gcc-debug -R test_sdk_toolchain --output-on-failure
```

结果：

- `test_sdk_toolchain` 通过。
- 新增测试覆盖 typed codec schema/envelope、opaque JSON、artifact payload、apkg interface metadata。

## Follow-ups

- 后续可给 SDK 增加更顺手的宏，例如 `OPENOCEAN_CODEC(Type, ...)`，但 v1 先保留普通 ADL 函数，避免宏污染。
- 后续可以增加 map/object policy，但必须显式排序键，不能让 `unordered_map` 直接参与 stable hash。
- Bellhop 插件接入时可先走 opaque JSON payload；等输出结构稳定后，再把压力场、到达结构、声线等拆成 artifact schema。
