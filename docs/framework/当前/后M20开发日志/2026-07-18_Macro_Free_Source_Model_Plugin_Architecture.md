# Macro-Free Source Model Plugin Architecture

日期：2026-07-18

状态：源码模型插件切片已验证；Studio/Distribution 产品迁移待后续独立收口。

## 1. 目标

将 `OpenOcean-Framework-Plugin-Bellhop` 重构为可复制的官方 SDK Demo，使第三方开发者可以按以下链路交付插件：

```text
已有 C++ 模型源码
-> 放入 package/model
-> 定义 typed contract 与 ADL codec
-> 定义一个普通 C++ plugin factory
-> OpenOcean SDK 生成 Worker 与 PackageSpec exporter
-> Official Builder 生成并验证 .apkg
```

Demo 必须直接编译 `OpenOcean-Bellhop` 源码库，不再要求开发者预先构建或配置 `OpenOceanBellhopWorker.exe`。

## 2. 不变量与边界

- `OpenOcean-Framework-Core` 继续只提供通用 SDK、Worker host、Stable ABI、Artifact 和 APKG 工具，不包含 Bellhop/SHD 物理语义。
- `OpenOcean-Bellhop` 继续是独立算法仓库，只导出可链接的模型 target。
- `OpenOcean-Framework-Plugin-Bellhop` 拥有 Bellhop 的 payload、Schema、节点、SHD Writer 和 Demo 场景。
- 跨进程仍使用 process worker、Stable ABI 和 ArtifactDescriptor；不开放跨仓 C++ DLL ABI。
- 原始模型指针不跨进程，复数场在模型返回前复制或直接写入 Framework 托管 Artifact。
- `.apkg` 只能由 Official Builder 生成，插件工程不得自行写 ZIP、manifest、digest 或 registry。
- 第三方模型源码不接受 OpenOcean 的宏扫描和命名强制；OpenOcean SDK 第一方源码、生成源码和官方 Demo 接入层接受本设计约束。

## 3. Google C++ 命名规则

新建和本轮修改的 SDK、插件接入层使用：

| 对象 | 规则 | 示例 |
| --- | --- | --- |
| 类型、结构体、枚举 | `PascalCase` | `BellhopComputeRequest` |
| 函数、局部变量、成员函数 | `snake_case` | `build_compute_plugin` |
| 常量 | `kPascalCase` | `kComputePluginId` |
| namespace | 小写 | `openocean::bellhop` |
| 文件、目录 | `snake_case` | `bellhop_compute_contract.cc` |
| CMake target | `snake_case` | `bellhop_compute_worker` |
| CMake option/cache variable | `UPPER_SNAKE_CASE` | `OPENOCEAN_SDK_ROOT` |
| 插件、Schema ID | 小写点号分隔 | `openocean.bellhop.compute` |
| APKG 文件 | `snake_case` | `bellhop_compute.apkg` |

历史 Bellhop 模型源码不因接入 Framework 而做全树命名重写。接入层不得复制其历史命名到新的公共 SDK API。

## 4. SDK 禁止宏定义

禁止宏定义的扫描范围：

```text
cpp/include/openocean/**
cpp/sdk/**
SDK 生成的第一方 *.h 和 *.cc
OpenOcean-Framework-Plugin-Bellhop/packages/**/plugin/**
```

以上范围不得出现第一方 `#define`。删除现有：

```text
OPENOCEAN_DETAIL_JOIN_IMPL
OPENOCEAN_DETAIL_JOIN
OPENOCEAN_PLUGIN_BINDING
```

允许：

- `#pragma once`；
- `#include`；
- 为平台选择而读取编译器或系统预定义宏的 `#if defined(...)`；
- SDK bundle 中不受 OpenOcean 控制的第三方头；
- 用户模型源码自己的宏。

SDK CI 增加精确扫描，发现第一方 SDK 或生成源码新增 `#define` 时失败。不得用生成文件、CMake `configure_file` 或编译选项绕过该门禁重新向用户暴露宏式 API。

## 5. Macro-Free Plugin Definition

SDK 新增普通 C++ 模板定义：

```cpp
template <typename Request, typename Response>
class CppModelPluginDefinition {
 public:
  using Executor = Result<Response> (*)(
      const Request&, WorkerInvocationContext&);

  [[nodiscard]] const PluginPackageSpec& package_spec() const;
  [[nodiscard]] int run_worker(
      int argc, const char* const* argv) const;
};
```

SDK 提供：

```cpp
template <typename Request, typename Response>
CppModelPluginDefinition<Request, Response> make_cpp_model_plugin(
    PluginPackageSpec package_spec,
    Result<Response> (*executor)(
        const Request&, WorkerInvocationContext&));
```

`Request` 与 `Response` 使用现有递归 ADL `openocean_codec`。Worker host 统一负责：

- process worker v3 请求循环；
- PayloadEnvelope 和 Stable ABI 解码/编码；
- request id、消息大小、timeout 和诊断约束；
- Artifact allocation/commit；
- executor 异常到结构化诊断的转换；
- reset、health 和 shutdown；
- 失败后的资源释放。

插件开发者只提供一个普通工厂函数：

```cpp
namespace openocean::bellhop {

CppModelPluginDefinition<BellhopComputeRequest, BellhopComputeResult>
build_bellhop_compute_plugin();

}  // namespace openocean::bellhop
```

## 6. CMake API

新增高层 API：

```cmake
openocean_add_cpp_model_plugin(
  TARGET bellhop_compute
  MODEL_TARGET OpenOceanBellhop::Model
  PLUGIN_HEADER openocean/bellhop/bellhop_compute_plugin.h
  PLUGIN_SOURCE plugin/src/bellhop_compute_plugin.cc
  FACTORY_FUNCTION openocean::bellhop::build_bellhop_compute_plugin
  OUTPUT bellhop_compute.apkg
)
```

CMake 必须验证：

- `MODEL_TARGET` 已存在；
- header/source 位于当前 package 根目录内；
- `FACTORY_FUNCTION` 只包含合法 C++ qualified identifier；
- OUTPUT 使用 `.apkg` 且位于配置的输出根内；
- SDK Builder、Validator 和所需 runtime 完整。

CMake 生成两个不含宏的内部源文件：

1. spec exporter：包含 `PLUGIN_HEADER`，调用 factory 的 `package_spec()`；
2. worker main：包含 `PLUGIN_HEADER`，调用 factory 的 `run_worker()`。

最终 package target 自动依赖模型库、Worker、spec exporter、Official Builder 和 APKG Validator。

## 7. Bellhop 模型 Target

`OpenOcean-Bellhop` 增加可被 `add_subdirectory` 使用的模型 target：

```cmake
add_library(openocean_bellhop_model STATIC ...)
add_library(OpenOceanBellhop::Model ALIAS openocean_bellhop_model)
```

该 target 只包含算法、参数、JSON 内存输入和结果读取能力，不包含：

- CLI `main`；
- Python binding；
- DLL export wrapper；
- Framework Worker；
- SHD Writer；
- OpenOcean SDK 依赖。

Bellhop CMake 必须改为 subproject-safe：不得覆盖父项目输出目录、全局编译 flags 或默认 C++ 标准。现有 standalone EXE、shared library、Python 和测试 target 继续可选构建。

## 8. Demo 目录

```text
OpenOcean-Framework-Plugin-Bellhop/
  CMakeLists.txt
  README.md
  sdk/

  packages/
    bellhop_compute/
      CMakeLists.txt
      model/
        openocean_bellhop/
      plugin/
        include/openocean/bellhop/
          bellhop_compute_contract.h
          bellhop_compute_plugin.h
          bellhop_compute_executor.h
        src/
          bellhop_compute_contract.cc
          bellhop_compute_plugin.cc
          bellhop_compute_executor.cc
      samples/
        munk_profile_request.json
      tests/
        bellhop_compute_contract_test.cc
        bellhop_compute_plugin_test.cc
        bellhop_compute_executor_test.cc

    bellhop_shd_writer/
      CMakeLists.txt
      model/
        include/shd_file_writer.h
        src/shd_file_writer.cc
      plugin/
        include/openocean/bellhop/
          bellhop_shd_writer_contract.h
          bellhop_shd_writer_plugin.h
          bellhop_shd_writer_executor.h
        src/
          bellhop_shd_writer_contract.cc
          bellhop_shd_writer_plugin.cc
          bellhop_shd_writer_executor.cc
      tests/
        shd_file_writer_test.cc
        bellhop_shd_writer_contract_test.cc

  scenarios/
    bellhop_compute_to_shd.json
  scripts/
    build_packages.ps1
    run_demo.ps1
```

`model/openocean_bellhop` 是固定 commit 的 Git submodule。开发者可通过显式 CMake cache path 使用本地 Bellhop checkout，但 Distribution 和 CI 必须使用被仓库锁定的 submodule，不能依赖 sibling 源码目录。

## 9. Package Identity Hard Cut

发布前直接删除旧 Demo 身份，不提供 alias：

| 旧身份 | 新身份 |
| --- | --- |
| `openocean.demo.oob` | `openocean.bellhop.compute` |
| `OOB.Run` | `Bellhop.Compute` |
| `oob_compute.apkg` | `bellhop_compute.apkg` |
| `oob.run.request.v1` | `openocean.bellhop.compute.request.v1` |
| `oob.complex_field.result.v1` | `openocean.bellhop.complex_field.result.v1` |
| `openocean.demo.oob_shd_writer` | `openocean.bellhop.shd_writer` |
| `OOB.ShdWriter` | `Bellhop.ShdWriter` |
| `oob_shd_writer.apkg` | `bellhop_shd_writer.apkg` |
| `oob.shd_writer.request.v2` | `openocean.bellhop.shd_writer.request.v1` |
| `oob.shd_writer.result.v2` | `openocean.bellhop.shd_writer.result.v1` |

两个新 package identity 从 `0.1.0` 开始。旧 plugin store、fixture、sample graph 和 golden snapshot 必须迁移或删除，避免新旧节点并存。

## 10. Developer Workflow

标准开发步骤：

```text
1. 复制 SDK bundle 到 sdk/，或设置 OPENOCEAN_SDK_ROOT。
2. 将模型作为 CMake library 放入 package/model。
3. 定义 Request/Response 与 ADL codec。
4. 编写 executor，将模型输入输出映射到 typed contract/Artifact。
5. 编写 build_*_plugin() 普通工厂函数。
6. 调用 openocean_add_cpp_model_plugin()。
7. cmake --build --target apkg。
8. Official Builder 与 Validator 自动生成并检查 APKG。
```

开发者不需要手写 Worker 协议循环、manifest、Schema JSON、PackageSpec JSON、ZIP、digest 或 registry。

## 11. 验收

### SDK

- SDK 第一方扫描范围内不存在 `#define`。
- 原 `OPENOCEAN_PLUGIN_BINDING` 不再存在，且不提供兼容宏。
- 外部 smoke project 只使用导出 SDK、普通 factory 和模型 target 即可构建 APKG。
- factory header/function/path 非法时 CMake fail-closed。
- typed Worker 对 health、run、reset、shutdown、坏 payload、timeout 和异常输出结构化结果。

### Bellhop Model

- 作为顶层项目和 `add_subdirectory` 子项目均可构建 `OpenOceanBellhop::Model`。
- 子项目模式不修改父项目输出目录、C++ 标准和全局 flags。
- 模型 target 不链接 Framework SDK。

### Bellhop Plugin

- clean checkout + SDK + initialized model submodule 能生成 `bellhop_compute.apkg` 和 `bellhop_shd_writer.apkg`。
- package inspect 只出现新 plugin/schema/node ID。
- Compute 直接链接模型 target，不查找外部 Worker EXE。
- Compute -> SHD Writer 生成真实 SHD，Snapshot/Trace/Report 使用新身份。
- Worker crash、非法 payload、Artifact digest mismatch 和 SHD 路径错误均结构化失败且资源归零。

### Product

- Distribution lock 增加并锁定 Bellhop 算法源码依赖事实。
- Studio 模板、场景和浏览器 E2E 使用 `Bellhop.Compute -> Bellhop.ShdWriter`。
- 当前源码和发行物不再包含旧 `openocean.demo.oob*`、`OOB.Run`、`OOB.ShdWriter` 或旧 APKG 文件名。
- Core、Service、Studio、Distribution、Docs 和插件仓的既有门禁全部通过。

## 12. 交付顺序

1. SDK 删除宏绑定并增加普通 factory exporter。
2. SDK 增加 typed process worker host 和高层 CMake API。
3. Bellhop 算法仓导出 subproject-safe 模型 target。
4. Bellhop 插件仓按 package 目录重构并引入模型 submodule。
5. 硬切换 package、node、schema 和 APKG 身份。
6. 更新 Distribution、Studio、场景、测试和当前文档。
7. 执行 clean SDK build、APKG certification 和真实浏览器 E2E。

代码提交必须按以上边界拆分，不能把 SDK、算法模型、插件重构和产品锁压成一个巨型提交。

## 13. 实施结果

本轮已经完成前三个仓库的职责切分：

| 仓库 | 提交 | 结果 |
| --- | --- | --- |
| `OpenOcean-Framework-Core` | `5663444`、`70419c7`、`e018912`、`822674f` | 普通 C++ factory、SDK 生成 typed worker/spec exporter、受校验共享 Artifact 读取，以及 run/request identity 分离 |
| `OpenOcean-Bellhop` | `d60d38a`、`7e2b8a0` | `OpenOceanBellhop::Model` 与内存 JSON 输入 API |
| `OpenOcean-Framework-Plugin-Bellhop` | `b187738` | 源码 submodule 直连、两个正式 `.apkg`、真实 Compute -> SHD E2E |

实际 Demo 采用一个根级固定 submodule：

```text
model/openocean_bellhop/
packages/bellhop_compute/
packages/bellhop_shd_writer/
```

这比每个 package 重复保存模型目录更清晰：Compute 链接模型 target，Writer 只链接自己的 SHD 格式库，二者仍各自生成独立 worker 和 `.apkg`。

已移除当前插件仓中的旧 `plugins/oob_*`、自定义 worker、旧 package identity 和外部 `OpenOceanBellhopWorker.exe` 路径。SDK、公有包装层和生成入口没有插件声明宏；Bellhop 模型内部历史宏不属于 SDK 管辖范围。

## 14. 防御性收口

- `Bellhop.Compute` 只公开会产生复数场的 `Coherent/Incoherent/SemiCoherent` 模式。
- 计算前限制线程、射线、轴长度和总场字节预算，避免模型先于共享内存预算耗尽进程。
- Writer 同时验证 schema、media type、dtype、layout、complex encoding、shape 和 field kind。
- SHD 使用唯一排他临时文件，并在摘要完成后原子发布；覆盖模式不再先删除旧文件。
- Windows 路径拒绝设备名、UNC、父目录穿越、symlink/junction/reparse point 和受保护系统目录。
- E2E workspace 使用所有权 marker，拒绝清空磁盘根、仓库根、仓库祖先和 reparse point。
- E2E AppHost 命令带超时，stderr 不再形成未消费管道。
- 两个 APKG 均嵌入完整 GPL-3.0 文本。

## 15. 验收证据

```text
Core CTest:                    97/97 passed
Bellhop plugin CTest:          2/2 passed
Compute APKG static validator: passed
Writer APKG static validator:  passed
Compute APKG smoke:            passed, resources quiescent
Compute -> SHD E2E:            passed
```

最终制品事实：

```text
bellhop_compute.apkg
  xxh256:b20ac081e2a79ab25d2c6cc93070c12a7a12b8139bff2e1c8de7f15720579c61

bellhop_shd_writer.apkg
  xxh256:ab08f03665eee2467003c032e86218f6e2f41031306e6bac63587cf85fd4b150

bellhop-pressure.shd
  bytes: 4092088
  sha256: 002822d903d0da97439c369e6760828c46f6d0d63de87154fe20c9618c46a175
```

RunSnapshot 与 SHD 文件摘要一致，终态资源为 quiescent。`OpenOcean-Bellhop/src/plugin/bellhop_process_worker.cpp` 的既有用户未提交修改未被本轮覆盖或提交。

## 16. 未完成边界

- Studio 与 Distribution 尚未切换到新的 Bellhop package/node ID。
- 本轮未执行 LCOV、sanitizer、MSVC 和长时 soak，不得据此标记 PBE-09B 完成。
- 绝对输出路径由本地同权限用户明确选择；Writer 已防御常见路径逃逸与 reparse point，但不把本地同权限恶意进程视为安全隔离边界。
