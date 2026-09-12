# 2026-06-27 SDK Toolchain v1

## Status

已提交并推送。

- Code commit: `8206e12 SDK feat: add plugin toolchain packaging`
- Docs commit: `3ea9ea0 docs: record SDK toolchain v1`

## Summary

SDK Toolchain v1 是 post-M20 插件基础设施收口切片，不是 M21。目标是让开发者用类似 `interface_bind` 的声明方式定义插件接口，由框架生成 manifest、payload schema、编辑器元信息、stub、sample payload，再由 builder 打包为 `.apkg` 目录包，installer 安装注册到本地插件仓库。

## Code Facts

涉及模块：

- `cpp/include/openocean/plugin/sdk.hpp`
- `cpp/src/plugin/sdk.cpp`
- `cpp/tools/openocean_plugin_builder/main.cpp`
- `cpp/tests/unit/plugin/test_sdk_toolchain.cpp`

主要能力：

- 显式字段声明式 `InterfaceBindBuilder`。
- `EditorPluginSpec` 与 `PluginSdkPackage` 生成。
- manifest、schema、C++/Python/command stub、sample graph、sample payload。
- `.apkg` 目录包构建与校验。
- installer registry 与 generation 语义对齐。

## Design Boundary

- v1 不幻想 C++ 自动反射。
- v1 `.apkg` 是目录包，不是 zip 单文件容器。
- Python 当前生成 Pydantic stub，不承诺完整 Python runtime package。
- SDK 不定义统一水声物理 payload；payload 仍由插件作者定义。

## Acceptance

SDK 切片要求覆盖：

- interface_bind 字段顺序稳定。
- 非法 id/version/schema/field name 被拒绝。
- 恶意路径和 digest mismatch 被拒绝。
- 同一 plugin 多版本可共存。
- 重复安装策略清晰，v1 默认拒绝覆盖。

## Follow-ups

- 后续 UI/插件编辑器从 SDK metadata 读取字段和节点描述。
- 后续真实算法插件进入 M20+N 时，必须通过 SDK 或等价 manifest/schema 入口接入。
