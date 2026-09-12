# Acceptance Standards

> 2026-09-13 单仓迁移：当前开发入口为
> [OpenOcean-Framework](https://github.com/OpenOceanAcoustic/OpenOcean-Framework)。
> Core、Service、Studio、Distribution、Docs 已合并；插件和算法仓继续独立。
> 当前目录与验收边界见 [单仓迁移说明](MONOREPO_MIGRATION.md)。

Date: 2026-06-27

本文件定义当前 OpenOcean Framework 的验收标准。所有后续开发、审计和收口报告都应引用这里，而不是引用旧执行计划。

## General Gate

每个代码切片完成时至少满足：

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug --output-on-failure
git diff --check
```

涉及覆盖率声明时使用：

```powershell
cmake --build --preset gcc-coverage
ctest --test-dir build/gcc-coverage --output-on-failure
cmake --build --preset gcc-coverage --target coverage
```

涉及 sanitizer 时使用：

```powershell
cmake --build --preset gcc-asan
ctest --preset gcc-asan --output-on-failure
cmake --build --preset gcc-ubsan
ctest --preset gcc-ubsan --output-on-failure
```

## Coverage Language

- “功能覆盖率 95%+”必须给出 feature matrix，列出已实现、暂缓、禁止项。
- “新增测试 100%”表示本切片声明范围内所有新增行为都有自动化测试或明确说明为什么只能手工验收。
- “全量测试通过”必须写出实际命令和结果。
- lcov/genhtml 报告可以生成到本地 build 或 docs 测试目录，但 docs 仓库不提交 genhtml 产物。

## Product Path Acceptance

产品路径必须证明：

```text
Graph JSON -> Runner compile -> ExecutionPlan -> Runner run -> DAG Runtime -> RunSnapshot -> HTML report
```

验收点：

- Graph JSON 能 round-trip。
- GraphCompiler 输出 ExecutionPlan，并带节点、边、schema、adapter、mapping、version facts。
- Runtime 只执行 ExecutionPlan。
- Runner 是产品 API。
- RunSnapshot 是 report 唯一事实源。
- cache 命中、失败、跳过、diagnostic 都进入 snapshot。
- HTML report 对所有外部字符串做 escape，不加载远程脚本或外部资源。

## Version And Cache Acceptance

版本治理相关改动必须验证：

- `plugin_id`、`plugin_version`、`abi_version`、`schema_id`、`schema_version` 可区分。
- 同一插件多版本不会互相覆盖。
- `VersionLock` 写入 RunSnapshot attributes。
- cache key 纳入 plugin/schema/adapter/mapping/generation 事实。
- schema migration 缺失链、非法迁移、异常迁移必须失败并输出诊断。
- hot reload 使用 generation，不做危险 DLL unload 或运行中替换。

## Payload And Adapter Acceptance

Payload/adapter 相关改动必须验证：

- payload schema 由插件作者定义。
- Core 只检查可序列化、schema/version、字段存在性、adapter/mapping 规则。
- declarative mapping 只允许低风险字段操作：`rename/select/default_value/scale/offset`。
- `unit_convert/slice/reshape/merge/split` 等高风险或语义不明操作不得在 Core 自动执行。
- adapter 是 manifest/registry/cache/snapshot 可审计的一等模块。

## SDK Acceptance

SDK Toolchain v1 验收点：

- `interface_bind` 能生成稳定的 `EditorPluginSpec`、manifest、payload schema、node spec。
- generated files 有稳定路径、内容和字段顺序。
- `.apkg` v1 是目录包，包含 package metadata、manifest、schema、editor metadata、stub、sample、digest。
- installer 校验路径安全、digest、schema、版本冲突。
- 默认重复安装同一 plugin id/version 应拒绝。
- 安装触发新的 registry generation。
- arithmetic example 能走 SDK package -> install -> registry/executor -> Runner -> RunSnapshot。

## Process Runtime Acceptance

进程级运行相关改动必须验证：

- 不继承不必要句柄。
- 进程超时必须 kill。
- stdout/stderr/message 有上限。
- request id 必须匹配。
- bad JSON、协议错误、reset/health 失败后 worker 不回池。
- working directory 必须在 pool root 内，禁止路径穿越。
- ProcessPool 是 opt-in 性能优化，不是绕过 Runner 的执行路径。

## Documentation Acceptance

当前文档改动必须检查：

```powershell
rg "<old-ui-mainline>|<old-domain-wrapper>|<old-acoustic-synthesis-mainline>" 当前 AGENTS.md README.md
rg "M21" 当前 AGENTS.md README.md
git diff --check
```

允许在 M20+N backlog 中讨论具体声场模型、声学合成链路和水声物理模块；不允许把它们写成 M00-M20 当前阻塞项。

SDK 和 ProcessPool 不应被写成 M21。它们是 post-M20 基础设施收口切片。

## Historical Archive Acceptance

旧文档压缩归档必须满足：

- 每个归档文件在 manifest 中记录原路径、归档包和 SHA256。
- 压缩包可列出内容。
- 默认阅读路径不散落旧执行计划。
- 归档只读，不作为当前需求源。
