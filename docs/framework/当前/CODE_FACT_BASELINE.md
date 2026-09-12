# Code Fact Baseline

> 2026-09-13 单仓迁移：当前开发入口为
> [OpenOcean-Framework](https://github.com/OpenOceanAcoustic/OpenOcean-Framework)。
> Core、Service、Studio、Distribution、Docs 已合并；插件和算法仓继续独立。
> 当前目录与验收边界见 [单仓迁移说明](MONOREPO_MIGRATION.md)。

Date: 2026-06-27

本文件把当前代码仓库事实固化为文档基线。后续 agent 不应再从旧执行计划推断当前状态，而应以本文件、当前设计文档和代码实现共同作为判断依据。

## Repository Baseline

代码仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-Core`

文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-Docs`

当前 C++ 主工程位于 `cpp/`，核心目标：

| Target | Fact |
| --- | --- |
| `openocean_core` | 静态核心库，包含 graph/compiler/runtime/cache/snapshot/version/sdk/process 等模块。 |
| `openocean_cli` | 产品级 CLI 入口，调用 `openocean::cli::run`。 |
| `openocean_plugin_builder` | SDK 工具入口，生成和检查 `.apkg` 目录包。 |
| `oo_command_mock_tool` | 测试 helper，用于 CommandRuntime 测试。 |
| `oo_process_pool_mock_worker` | 测试 helper，用于 ProcessPool 测试。 |

当前构建预设以 MSYS2 UCRT GCC 为主：

```text
gcc-debug
gcc-release
gcc-ci
gcc-asan
gcc-ubsan
gcc-coverage
msvc-debug
```

第三方依赖事实：

- `nlohmann/json`：JSON serialization / semantic object。
- `yaml-cpp`：manifest/config/authoring YAML，不作为 runtime payload。
- `Catch2`：单元测试。
- `mimalloc`：可选内存分配器。
- `pybind11`：存在于 third-party，但当前产品主线不以 pybind-only 作为插件安全边界。

## Core Module Facts

| Area | Public headers | Current role |
| --- | --- | --- |
| Base | `base/status.hpp`, `base/result.hpp` | 错误、结果、结构化失败基础。 |
| Diagnostics | `diagnostics/diagnostic.hpp`, `diagnostics/diagnostic_sink.hpp` | 编译、运行、CLI、migration、SDK 的统一诊断。 |
| Blueprint | `blueprint/graph.hpp`, `node.hpp`, `pin.hpp`, `edge.hpp` | 用户图表达层，支持 JSON round-trip、edge-level field bindings。 |
| Types | `types/pin_type.hpp`, `type_registry.hpp`, `conversion_rule.hpp` | Pin type 注册、校验和连接约束。 |
| Schema | `schema/schema.hpp`, `registry.hpp`, `validator.hpp`, `migration_registry.hpp` | Payload/schema 版本与迁移注册。 |
| Compiler | `compiler/graph_compiler.hpp`, `execution_plan.hpp` | Graph -> ExecutionPlan，执行图不可绕过。 |
| Runtime | `runtime/dag_executor.hpp`, `run_context.hpp`, `scheduler.hpp`, `task.hpp` | 执行编译后的 plan，记录事件、缓存、payload。 |
| API | `api/runner.hpp` | 产品级 compile/run 入口。CLI/UI/SDK 应走 Runner 或 Runner 产物。 |
| Cache | `cache/cache_key.hpp`, `cache_store.hpp`, `fingerprint.hpp` | Runtime cache、fingerprint、artifact metadata。 |
| Provenance | `provenance/run_snapshot.hpp`, `provenance_writer.hpp` | RunSnapshot 数据模型和落盘。 |
| Report | `report/html_report.hpp` | 只读 RunSnapshot HTML renderer，必须 escape HTML。 |
| CLI | `cli/cli.hpp` | `validate/run/report` 产品入口。 |
| Plugin | `plugin/manifest.hpp`, `node_manifest.hpp`, `editor_exporter.hpp`, `hot_reload.hpp`, `sdk.hpp` | Manifest、editor metadata、safe reload、SDK package。 |
| Contracts | `contracts/payload_schema.hpp`, `field_binding.hpp`, `adapter_contract.hpp`, `artifact_ref.hpp` | Payload/adapter/mapping/ArtifactRef 边界。 |
| Command | `command/command_runtime.hpp` | 一次性命令进程运行时。 |
| Python | `python/python_worker.hpp` | 进程管道式 Python worker，不是嵌入式 Python 主线。 |
| Process | `process/process_pool.hpp`, `process/protocol_worker_runtime.hpp` | 本地持久 worker 进程池基础设施；协议型 worker runtime facade 已可通过 DAG NodeExecutor 接入。 |
| Versioning | `versioning/version_contract.hpp`, `version_lock.hpp` | 插件版本、schema 版本、version lock、cache/snapshot 事实。 |
| Control | `control/control_flow.hpp` | foreach/if/while/subworkflow 控制流表达与 runtime options。 |
| Resource | `resource/*` | 临时目录、原子写、资源管理、进程/file/plugin handle 抽象。 |
| Memory | `memory/*` | arena/object pool/memory pool/budget 基础设施。 |
| IO | `io/yaml.hpp` | yaml-cpp backed YAML 支持，仅限 authoring/config。 |
| Data contracts | `schema/*`, `types/*`, `contracts/*`, `artifact/*`, `wire/*` | Core 只提供通用 schema、类型、Stable ABI 与 Artifact 契约；历史 `signal/*`、`acoustics/*` 领域对象均已移除。 |

## Execution Contract

当前产品执行链路必须保持：

```text
Blueprint Graph JSON
  -> blueprint::Graph::from_json
  -> api::Runner::compile
  -> compiler::GraphCompiler::compile
  -> compiler::ExecutionPlan
  -> api::Runner::run
  -> runtime::DAGExecutor
  -> runtime::RunContext
  -> provenance::RunSnapshot
  -> report::HtmlReportBuilder / CLI report
```

禁止形成第二条产品执行路径，例如 CLI 直接调用 GraphCompiler + DAGExecutor 并自己拼 report。

## Public Class Baseline

必须被后续设计保护的关键公共类型：

| Type | Namespace | Meaning |
| --- | --- | --- |
| `blueprint::Graph` | `openocean::blueprint` | 用户图、节点、边、子图、JSON round-trip。 |
| `compiler::ExecutionPlan` | `openocean::compiler` | Runtime 唯一直接执行对象。 |
| `compiler::PlanNode` / `PlanEdge` | `openocean::compiler` | 编译后的节点、边、版本、schema、adapter、mapping 事实。 |
| `compiler::CompileOptions` | `openocean::compiler` | 编译选项和兼容入口；edge field binding 是正式图持久化入口。 |
| `runtime::DAGExecutor` | `openocean::runtime` | DAG 调度和执行。 |
| `runtime::RunContext` | `openocean::runtime` | 运行时 payload/cache/event/diagnostic 聚合点。 |
| `api::Runner` | `openocean::api` | 产品级 compile/run API。 |
| `provenance::RunSnapshot` | `openocean::provenance` | 报告、审计和复现事实源。 |
| `report::HtmlReportBuilder` | `openocean::report` | 离线 HTML 报告生成。 |
| `contracts::FieldBinding` | `openocean::contracts` | declarative mapping 和字段连接。 |
| `contracts::AdapterManifest` | `openocean::contracts` | adapter 一等模块契约。 |
| `schema::MigrationRegistry` | `openocean::schema` | schema version migration 注册与诊断。 |
| `versioning::VersionLock` | `openocean::versioning` | plugin/schema/adapter/mapping 可复现事实。 |
| `plugin::InterfaceBindBuilder` | `openocean::plugin` | SDK interface_bind 声明层。 |
| `plugin::ApkgPackage` | `openocean::plugin` | `.apkg` 目录包事实。 |
| `plugin::HotReloadManager` | `openocean::plugin` | generation-based safe reload。 |
| `process::ProcessPoolManager` | `openocean::process` | opt-in 进程池管理。 |
| `process::ProtocolWorkerRuntime` | `openocean::process` | `openocean.process_worker.v1` 协议 worker 的池化/one-shot runtime facade。 |

## Tests Present In Code

当前 `cpp/tests/unit/` 覆盖下列范围：

```text
api, base, blueprint, cache, cli, command, compiler, concurrency,
contracts, control, core, diagnostics, e2e, hashing, logging,
memory, nodes, plugin, process, provenance, python, report,
resource, runtime, schema, signal, types, versioning
```

代表性验收测试：

- `test_m20_e2e_regression_gate.cpp`：M20 端到端回归门。
- `test_runner_api.cpp`：Runner 产品 API。
- `test_openocean_cli.cpp`：CLI validate/run/report。
- `test_html_report.cpp`：RunSnapshot HTML report。
- `test_version_contract.cpp`、`test_migration_registry.cpp`、`test_versioned_execution_plan.cpp`：M19 版本治理。
- `test_sdk_toolchain.cpp`：SDK interface_bind、apkg、installer。
- `test_process_pool.cpp`：ProcessPool v1 安全基础设施。
- `test_protocol_worker_runtime.cpp`：协议型 worker 通过 ProcessPool/DAG Runtime/RunSnapshot 的生产形态接入。

## Current Fact Corrections

这些修正用于防止后续 agent 把历史计划误读成当前事实：

- Studio UI 已有 React Flow 风格的 socket/control/sink 原型和 FastAPI 控制面契约，但它不是 M00-M20 的验收阻塞项。
- Bellhop 属于 M20+N 领域插件/OOB 验证方向，不再是 M14 Core 主线。
- Core 不冻结统一水声物理 payload；领域字段由插件 schema、adapter、payload 和 M20+N 算法插件表达。
- 进程池只服务显式接入的 process worker；one-shot process 仍是安全兜底。
- `.apkg` v1 是目录包，不是 zip 单文件容器。
- Python 插件当前通过进程/协议边界接入；pybind 不是默认生产安全边界。
