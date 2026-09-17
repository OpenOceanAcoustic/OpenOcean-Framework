# Post-M20 Development Changelog

- [2026-09-14 Domain-Marine 与通用契约 SDK](后M20开发日志/2026-09-14_DOMAIN_INTEGRATION.md)：独立公共类型、精确闭包、完整对象自动连线、Python 模型包、静态证据及暂缓测试。

- [2026-09-13 Framework 单仓迁移](后M20开发日志/2026-09-13_Framework_Monorepo_Migration.md)：完整历史、同仓契约和发行入口。

## 2026-07-18 - OpenOcean Framework Family Repository Rename

- 仓库身份统一为 `OpenOcean-Framework-Core/Service/Studio/Distribution/Docs`；Bellhop 参考插件使用 `OpenOcean-Framework-Plugin-Bellhop`，仍是 Core 之外的 SDK 消费者。
- Core、Service、Studio、Distribution、Docs 与 OOB 的当前导航、默认 sibling 路径和 Distribution lock 已完成硬切换，不保留旧名兼容别名。
- Service 通过固定 OpenAPI 检查与 43 项 pytest；Studio 通过 OpenAPI lock、55 项 Vitest 和生产构建；Distribution lock 精确验证 4 个组件 commit、源码归档摘要和 OpenAPI 摘要。
- Core 两次全量 97 项均为 96 项通过；APKG certification 的功能、故障矩阵和资源归零全部通过，但 Windows isolation root 清理稳定触发句柄竞争，定向复跑 1/1 通过。该既存质量阻塞需独立修复，不能记为全量通过。
- 本地 Core、Service、Studio、Distribution、Docs 已全部移动到标准目录；Core/Docs 主检出与 PBE linked worktree 已完成 `git worktree repair`，新路径均可正常识别 Git 根和分支。
- 旧顶层 `OpenOcean-Framework` 已不再是仓库，其生成物已原样移入 `.codex-tmp/legacy-OpenOcean-Framework-generated`；旧 `.codex-worktrees/OpenOcean-Framework-pbe1` 也已无 `.git`，仅因现有进程占用构建产物而暂留为生成物外壳，不得作为仓库使用。
- `OpenOcean-OOB-Plugin` 已硬切换为 `OpenOcean-Framework-Plugin-Bellhop`；Distribution BOM 角色同步改为 `bellhop_reference_plugin`，运行期插件/schema/ABI ID 不变。
- GitHub 新仓创建、远端重绑和推送等待 `gh auth login`，不自动创建旧名兼容仓库。
- 事实源：[执行记录](后M20开发日志/2026-07-18_OpenOcean_Framework_Family_Rename_Execution.md)、[改名设计](后M20开发日志/2026-07-18_OpenOcean_Framework_Family_Rename_Design.md)。

## 2026-07-18 - Macro-Free Source Model Plugin Architecture

- Bellhop 官方 Demo 改为直接编译 `OpenOcean-Bellhop` 模型源码 target，不再依赖预构建 Worker EXE。
- OpenOcean SDK 第一方接口与生成源码禁止 `#define`，删除 `OPENOCEAN_PLUGIN_BINDING`，改用普通 C++ plugin factory。
- 每个 `.apkg` 使用独立 package 目录，模型、contract、executor、plugin spec、sample 和 tests 按职责分离。
- 对外身份硬切换为 `openocean.bellhop.compute`、`openocean.bellhop.shd_writer`、`Bellhop.Compute`、`Bellhop.ShdWriter`。
- 状态：设计已批准，代码尚未实施。事实源：[设计文档](后M20开发日志/2026-07-18_Macro_Free_Source_Model_Plugin_Architecture.md)。

## 2026-07-17 - OpenOcean Series Repository Split Gate v1

- 从 `d777250` 建立不重写 Framework 公开历史的拆分基线。
- 独立建立 OpenOcean-Framework-Service、OpenOcean-Framework-Studio 与 OpenOcean-Framework-Distribution；OpenOcean-Framework-Core 只保留 C++ Core、AppHost、SDK、Builder、Installer 和 Stable ABI。
- 固化 `openocean.app_host.control.v1`、`openocean.service.rest.v1`、固定 OpenAPI 和 `openocean.distribution.lock.v1`。
- fresh-clone 验证：Framework 97/97、Service 42 passed/1 intentional skip、Studio 55/55 + build + Playwright 4/4、OOB 3/3；OpenAPI 生成后工作区无漂移。
- 状态：Local Implementation Verified；Private GitHub 仓库创建与最终 fresh-clone certification 待完成；PBE-09 仍为 Implementing。
- 事实源：[系列仓库导航](OPENOCEAN_SERIES_REPOSITORIES.md)、[PBE-09 拆仓门禁](宏大里程碑/PBE-1_Production_Blueprint_Engine/PBE-09_REPOSITORY_SPLIT_GATE.md)、[开发日志](后M20开发日志/2026-07-17_OpenOcean_Series_Repository_Split.md)。

## 2026-07-16 - PBE-08 Studio Blueprint Authoring Closure v1

- 将真实 OOB 混合控制流验收中的五条 exec 边全部改为 Studio 可见鼠标拖线，不再由测试直接调用图变更 HTTP API。
- 插件卡片在同一顶部控制条展示 exec 输入/输出；连线支持键盘与右键删除。
- 连线失败后重载后端 BlueprintDocument，revision 冲突不再遗留前端幽灵边。
- 修复 Windows file-backed session/run 原子写入期间的无锁读取竞态。
- Studio 流程目录测试完整覆盖 Entry/Branch/Sequence/ForEach/While/Continue/Break/Phi/Return。
- 功能证据：CTest 97/97、Python 31 passed/1 skipped、Vitest 47/47、生产构建、普通 Playwright 4/4、真实服务 Chromium 4/4；新增全 Flow 目录与 Sequence 可视化运行门禁，OOB true 分支生成 4,092,088-byte SHD，false 分支跳过插件链。
- 状态：Functional Gate Verified；PBE-08 仍为 Implementing，覆盖率、sanitizer、恢复 UX 和大型 Trace 等生产门禁未关闭。

## 2026-07-16 - PBE-04/05 OOB Hybrid Studio Acceptance

- 使用真实 OOB Compute 与 OOB SHD Writer `.apkg` 验收前端混合控制流。
- 验收图覆盖 `Flow.Entry -> Branch -> OOB -> Writer -> Return` 及未选分支跳过。
- true 分支必须生成真实 SHD；false 分支必须不启动插件链并在 Snapshot 标记 `skipped_by_control`。
- FlowNode 条件编辑、流程 Inspector、蓝图刷新和前端预检已完成；修复 Hybrid activation 跨 schema mapping 使用错误 schema 的 Core 缺陷。
- 真实 OOB true 分支生成 4,092,088-byte SHD；false 分支在 Snapshot/Trace 中审计为 `skipped_by_control` 且不产生文件。
- 修复：Hybrid activation 子上下文共享父 run TraceRecorder，进程 worker requested/completed 事件进入 `.ootrace`；socket 连接状态按节点隔离，字段刷新与 E2E 持久化等待消除竞态。
- 验证：CTest 97/97、Python 30 passed/1 skipped、UI 45/45、普通 Playwright 4/4、真实 OOB/Composite Playwright 3/3。
- 状态：Functional Gate Passed; Production Certification Pending。LCOV、sanitizer 与长期 soak 仍未认证。

## 2026-07-16 - PBE-05 Composite Blueprint APKG v1

- 建立 Workflow/Function Blueprint 到可安装 `.apkg` 的正式生产路径。
- 采用 CallFrame 执行、精确依赖锁、引用优先且可选递归内嵌的包模型。
- 已安装包不可原地修改；Studio 编辑时自动派生项目工作副本。
- Studio 已能从项目资产调用 Official Builder 发布复合包，并以单个复合节点执行真实 OOB -> SHD 链路。
- 状态：Implementing / Functional gates passed; certification pending。C++ 97/97、Python 30 passed/1 skipped、UI 40/40、Playwright 4/4、真实 OOB Playwright 2/2；LCOV 与 sanitizer 待认证。

## 2026-07-15 - PBE-1 Hybrid Control Context

- 保留现有 Dataflow DAG，新增显式 `hybrid_token` 控制平面。
- 引入层级 ContextAddress、事务 ActivationContext、ExecutionPlan v4 与 Framework-owned Flow 节点。
- 插件只输出类型化条件数据，不取得 token 或 Graph 跳转权限。
- 状态：Functional gates passed; certification pending。C++ 97/97、Python 29 passed/1 skipped、UI 36/36、Playwright 4/4；LCOV/sanitizer/100-run/真实 OOB Hybrid 认证待后续门禁。

## 2026-07-13 - APKG Driven Node Cards v1

- 固化 `.apkg -> NodeTemplate Catalog -> Studio Generic NodeCard` 展示链路。
- 插件类型名称由包内事实决定，BlueprintDocument 只保存可选实例别名。
- 状态：Implementing。

- 2026-07-12: PBE-06 Blueprint Debugger v1 implemented with Engine-owned
  run-scoped sessions, safe node/event/callable boundaries, stepping, bounded
  watches, call stacks and AppHost/FastAPI controls. Certification pending.

Date policy introduced: 2026-06-27

本文是 M20 后基础设施切片的统一入口。M00-M20 已作为通用蓝图式仿真框架闭环收口；M20 后不再继续用散落的里程碑执行计划目录承载 SDK、ProcessPool、Pause/Resume 等横向能力，而是按日期追加开发更改日志。

## Scope

Post-M20 changelog 覆盖：

- SDK Toolchain、interface_bind、plugin builder、apkg、installer。
- 进程型插件运行时、ProcessPool、ProtocolWorkerRuntime。
- Context lifecycle：pause/checkpoint/resume/cancel 优先级。
- 插件安装、版本治理增量、远程 worker、容器 worker、未来 UI 接入前置基础设施。

不覆盖：

- M00-M20 已收口事实重写。
- M20+N 水声核心算法细节设计。
- 历史归档材料的重新解释。

## Changelog Rules

每个后 M20 切片必须新增一条日期日志：

```text
当前/后M20开发日志/YYYY-MM-DD_<slice_name>.md
```

每条日志至少包含：

- Status：设计中、实现中、已测试待提交、已提交、已推送。
- Code facts：涉及的代码模块、公共 API、测试文件。
- Design boundary：本切片不做什么。
- Acceptance：执行过或必须执行的命令。
- Follow-ups：后续风险、未完成项、下一步切片。

旧式散落计划若有保留价值，先移入：

```text
预归档/YYYY-MM-DD_M20后原始文档预归档/
```

然后在本 changelog 中写出当前事实口径。预归档不作为默认执行依据。

## Entries

| Date | Entry | Status | Commit / Fact |
| --- | --- | --- | --- |
| 2026-07-12 | [PBE-01 Trace Foundation](后M20开发日志/2026-07-12_PBE1_Trace_Foundation.md) | Verified for phase scope | Versioned `.ootrace`, bounded channels, Runner/Snapshot integration, 95.68% trace lines, 1.963% standard overhead |
| 2026-07-12 | [PBE-05 Blueprint Language v1](后M20开发日志/2026-07-12_PBE1_PBE05_Blueprint_Language.md) | Implementing | Typed function assets, ExecutionPlan v3, CallFrame, transactional state and static interface dispatch |
| 2026-06-27 | [SDK Toolchain v1](后M20开发日志/2026-06-27_SDK_Toolchain_v1.md) | 已提交并推送 | code `8206e12`, docs `3ea9ea0` |
| 2026-06-27 | [ProcessPool v1](后M20开发日志/2026-06-27_ProcessPool_v1.md) | 已提交并推送 | code `f3fbf4f`, docs `6c5efbd` |
| 2026-06-27 | [ProtocolWorkerRuntime Integration](后M20开发日志/2026-06-27_ProtocolWorkerRuntime_Integration.md) | 已提交，待推送 | code `bec79dd`, docs `512e6bf` |
| 2026-06-27 | [Context Lifecycle Pause v1](后M20开发日志/2026-06-27_Context_Lifecycle_Pause_v1.md) | 已提交，待推送 | code `277871f`, docs `512e6bf` |
| 2026-06-27 | [Context Resume v1](后M20开发日志/2026-06-27_Context_Resume_v1.md) | 已实现并定向测试，待提交 | workspace changes in runner/runtime resume lifecycle |

| 2026-06-27 | [SharedArtifact Data Plane + Bellhop apkg v1](后M20开发日志/2026-06-27_SharedArtifact_Bellhop_apkg_v1.md) | 已实现并定向测试，待提交 | Framework shared artifact/process v2 + Bellhop worker/apkg |
| 2026-06-28 | [Stable ABI v1](后M20开发日志/2026-06-28_Stable_ABI_v1.md) | 已实现并全量测试，待提交 | OpenOcean wire stable ABI + SDK interface hash + process_worker.v3 |
| 2026-06-28 | [SDK Payload Binding Modes v1](后M20开发日志/2026-06-28_SDK_Payload_Binding_Modes_v1.md) | 已实现并定向测试，待提交 | Field DSL + ADL typed codec + opaque JSON/artifact payload modes |

| 2026-06-28 | [OOB SDK E2E Feasibility Gate](后M20开发日志/2026-06-28_OOB_SDK_E2E_Feasibility_Gate.md) | Verified | SDK-built OpenOcean-Bellhop apkg passes plugin store -> runtime resolver -> Runner -> RunSnapshot/report |
| 2026-07-02 | [Application Facade v1](后M20开发日志/2026-07-02_Application_Facade_v1.md) | Verified | C++ engine facade for session, graph patch, plugin install/resolve, run control, events, snapshot/report |
| 2026-07-02 | [Headless Application Host v1](后M20开发日志/2026-07-02_Headless_Application_Host_v1.md) | Verified | Local scenario JSON host drives Facade without FastAPI/UI/network dependencies |
| 2026-07-02 | [Core Engine Closure Gate v1](后M20开发日志/2026-07-02_Core_Engine_Closure_Gate_v1.md) | Verified | Core pre-runtime plan validation + RunSnapshot comparator/consistency gate; full suite 64/64 |

## Current Baseline

当前 M20 后的主判断：

```text
M20 closed framework gate
  -> SDK Toolchain v1
  -> ProcessPool v1
  -> ProtocolWorkerRuntime opt-in integration
  -> Context Lifecycle Pause/Checkpoint boundary
  -> Context Resume from RunSnapshot/cache boundary
  -> Stable ABI v1 payload envelope boundary
  -> SDK Payload Binding Modes v1
  -> OOB SDK E2E Feasibility Gate
  -> Application Facade v1
  -> Headless Application Host v1
  -> Core Engine Closure Gate v1
  -> SDK Developer Log v1
  -> FastAPI Service Adapter v1
  -> FastAPI Local Ops v2
  -> FastAPI Interactive Control v3
  -> UI Control Plane Contract v1
  -> M20+N acoustic domain plugins later
```

## 2026-07-04 Addendum

| Date | Entry | Status | Fact |
| --- | --- | --- | --- |
| 2026-07-04 | [Field-Level Payload Blueprint v1](后M20开发日志/2026-07-04_Field_Level_Payload_Blueprint_v1.md) | Verified | Plugin editor schema leaf fields + Runtime payload overlay + React Flow field-level node controls |
| 2026-07-04 | [UI Socket Blueprint v2](后M20开发日志/2026-07-04_UI_Socket_Blueprint_v2.md) | Implemented, awaiting full regression verification | Plugin payload fields become sockets; fixed values use Builtin.Value control nodes; outputs connect to Builtin.Sink nodes through field bindings |

| 2026-07-05 | [Backend Socket Contract Gate v1](后M20开发日志/2026-07-05_Backend_Socket_Contract_Gate_v1.md) | Verified | Backend-owned socket templates, value-control/sink graph mutation APIs, AppHost commands, and FastAPI endpoints |
| 2026-07-05 | [Post-M20 Completeness Goals](后M20开发日志/2026-07-05_PostM20_Completeness_Goals.md) | Active | Six architecture-deepening goals: Application Control, APKG Validation Gate, SDK Authoring, Process Data Plane, Current Facts Docs, Studio Schema Interpreter |
| 2026-07-05 | [Application Control Contract v1](后M20开发日志/2026-07-05_Application_Control_Contract_v1.md) | Implemented, awaiting full regression verification | C++ app control command catalog exposed through app_host and surfaced by FastAPI /contract |
| 2026-07-05 | [Studio Schema Interpreter v1](后M20开发日志/2026-07-05_Studio_Schema_Interpreter_v1.md) | Implemented, awaiting full regression verification | UI schema/YAML/default payload/control-sink inference extracted from App.tsx into schemaInterpreter |
| 2026-07-05 | [SDK Package Authoring Module v1](后M20开发日志/2026-07-05_SDK_Package_Authoring_Module_v1.md) | Implemented, awaiting full regression verification | SDK generated files now have a reusable authoring index for schema/interface/stub/sample/log/runtime facts |
| 2026-07-05 | [Process Runtime Data Plane Module v1](后M20开发日志/2026-07-05_Process_Runtime_Data_Plane_Module_v1.md) | Implemented, awaiting full regression verification | Process worker, Stable ABI envelope, artifact descriptor, cache, and snapshot facts now share a data-plane materializer |
| 2026-07-05 | [Current-Facts Documentation Module v1](后M20开发日志/2026-07-05_Current_Facts_Documentation_Module_v1.md) | Implemented, awaiting full regression verification | Current service README and authoritative docs now have a lint gate for stale phrases and mojibake markers |

## 2026-07-11 Addendum

| Date | Entry | Status | Fact |
| --- | --- | --- | --- |
| 2026-07-11 | [Blueprint Document Cache Consistency Gate v1](后M20开发日志/2026-07-11_Blueprint_Document_Cache_Consistency_Gate_v1.md) | Verified and committed | Code `e5acf33`; versioned BlueprintDocument, atomic revisioned patches, configuration-aware cache identity, strict product compiler catalog, snapshot/resume digest checks; CTest 73/73 and Python 20/20 passed |

## 2026-07-12 Addendum

| Date | Entry | Status | Fact |
| --- | --- | --- | --- |
| 2026-07-12 | [PBE-1 Production Blueprint Engine](后M20开发日志/2026-07-12_PBE1_Production_Blueprint_Engine.md) | Implementing | Production-closure umbrella over M00-M20; PBE-00 governance and fresh isolated baseline are the entry gate |
| 2026-07-12 | [PBE-02 Reliability Gate](后M20开发日志/2026-07-12_PBE1_Reliability_Gate.md) | Implementation verified; certification pending | Exact resource ledger, bounded failure evidence, process fault matrix, auditable soak runner; 60 s smoke passed, 1 h/8 h pending |
| 2026-07-12 | [PBE-03 Asset and Transaction Gate](后M20开发日志/2026-07-12_PBE1_PBE03_Asset_Transaction.md) | Implementation verified; coverage pending | Stable project assets, durable transactions, persistent Undo/Redo, autosave, recovery, irreversible trash purge and asset-level semantic diff; Debug 87/87, Python 21 passed/1 skipped, UI build passed |
| 2026-07-12 | [PBE-04 Hybrid Simulation Scheduler](后M20开发日志/2026-07-12_PBE1_PBE04_Hybrid_Scheduler.md) | Functional gates passed; certification pending | Document/Plan v2, deterministic events, fixed-step domains, durable external events, stateful checkpoint/replay, Runner/Engine integration and worker v4; LCOV/sanitizer/100-run certification deferred |

## 2026-07-03 Addendum

| Date | Entry | Status | Fact |
| --- | --- | --- | --- |
| 2026-07-03 | [SDK Developer Log v1](后M20开发日志/2026-07-03_SDK_Developer_Log_v1.md) | Implemented, targeted-tested | SDK `interface_bind().sdk_log(...)`, `.apkg package.json.sdk_log`, plugin store registry `sdk_log`, Bellhop SDK package developer log template |
| 2026-07-03 | [FastAPI Service Adapter v1](后M20开发日志/2026-07-03_FastAPI_Service_Adapter_v1.md) | Verified | Local FastAPI glue layer over `openocean_app_host.exe`; no pybind/WebSocket/runtime bypass |
| 2026-07-03 | [FastAPI Local Ops v2](后M20开发日志/2026-07-03_FastAPI_Local_Ops_v2.md) | Implemented, Python-tested | `/ops/*` local health/config/state/runs/reconcile/cleanup/logs; cleanup excludes plugin store/cache/build/user paths |
| 2026-07-03 | [FastAPI Interactive Control v3](后M20开发日志/2026-07-03_FastAPI_Interactive_Control_v3.md) | Implemented, Python-tested, C++ targeted-tested | `openocean_app_host interactive` NDJSON bridge + FastAPI persistent adapter + run pause/cancel/resume endpoints |
| 2026-07-03 | [UI Control Plane Contract v1](后M20开发日志/2026-07-03_UI_Control_Plane_Contract_v1.md) | Implemented, Python-tested | `/contract` + OpenAPI DTO examples + FastAPI-only UI-ready E2E contract gate |

SDK 与 ProcessPool 是基础设施收口，不是 M21。Pause/Resume 也应作为 context lifecycle 基础设施切片处理，不应把它混入水声算法开发。
# 2026-07-13 - OOB Demo Visual Closure v1

- Froze PBE feature expansion in favor of the immediate product loop.
- Added copyable SDK CMake package support and compressed APKG v2.
- Established the external three-plugin OOB demo workspace.
- Verified the backend chain through AppHost, Runner, Snapshot and Report.
- Real Chromium/Playwright drag/drop closure passed: three compressed APKGs,
  inline payload fields, two socket connections, strict validate/run, and a
  128-byte artifact with SHA-256
  `e1312aa2f532b2c9519b30ca083b48ffd3baccfb4dd98a068c1486dc8c53ce5c`.
- Full repository regression passed: CTest 100/100, Python 24 passed with 1
  intentional skip, UI production build passed, and real Chromium E2E 2/2.
- Status: functionally verified; release certification remains a separate gate.

# 2026-07-13 - Unified Interface Bind and Official Builder v1

- Added `openocean.plugin_package_spec.v1` as the shared SDK/Builder fact source.
- Added SDK `openocean_add_plugin()` automatic descriptor export and official packaging.
- Migrated the external OOB demo plugins away from a custom package builder.
- Added canonical node roles, explicit Adapter contracts and backend Adapter recommendations.
- Added the controlled Generic CLI packaging/runtime path and Builder frontend contract.
- Status: functionally verified. CTest 101/101, Python 25 passed with 1 intentional
  skip, UI tests 17/17, production build, and real Chromium E2E 2/2 passed.

# 2026-07-13 - Real OOB Interface Bind and SHD Closure v1

- Superseded as the target architecture by the independent Compute -> SHD
  Writer closure below; retained as historical evidence only.
- Replaced the fake OOB `.dat` fixture in the product demo with the real OOB process worker.
- Generated 16 OOB input sockets and 3 output sockets directly from `interface_bind` metadata.
- Routed the real `.shd` through Framework-owned shared memory, an explicit OOB Adapter, and File Export.
- Added bounded worker console diagnostics to RunContext, Snapshot, FastAPI and Studio Output.
- Added File Export path, bytes and SHA-256 to node provenance.
- Verified CTest 101/101, Python 25 passed/1 skipped, UI 19/19, production build, and real Chromium OOB E2E 1/1.
- Status: Functionally Verified; physical-result and release certification remain separate gates.

# 2026-07-13 - OOB Complex Field to SHD Writer Closure v1

- Corrected the demo boundary: OOB Compute must return a Framework-owned
  complex-field artifact and typed metadata, not call its private SHD exporter.
- Defined an independent process-level OOB SHD Writer `.apkg` as the owner of
  SHD serialization and controlled output paths.
- Raw OOB pointers remain process-private; cross-process data uses a complex64
  SharedArtifact descriptor plus Stable ABI metadata.
- Verified the installed-package AppHost chain, 4,092,088-byte SHD output,
  Snapshot/Report/Trace, CTest 101/101, OOB tests 3/3, Python 25 passed with 1
  intentional skip, UI tests 19/19, production build, APKG static validation,
  and real Chromium drag/run/export E2E 1/1.
- Status: Functionally Verified. Native `process_worker.v3` PayloadEnvelope
  input/output remains pending; the audited runtime protocol is v2.

# 2026-07-13 - OOB Compute to SHD Writer Chinese Studio Closure v2

- Supersedes the v1 field-ownership contract while retaining v1 as historical
  evidence.
- Compute exposes only complex fields and algorithm-produced axes/labels.
- SHD Writer owns title, plot type, attenuation, output path, overwrite policy,
  dimension derivation and SHD serialization.
- Chinese becomes the default visible Studio language; stable contract IDs and
  diagnostic codes remain untranslated.
- Verified OOB Compute `1.3.0` and OOB SHD Writer `1.1.0` through the Chinese
  Studio drag/connect/configure/run/export workflow.
- Status: Functionally Verified. Framework 101/101, OOB 3/3, Python 25 passed
  with 1 intentional skip, UI 20/20, production build and real Chromium E2E
  1/1 passed. Native process_worker.v3 remains a separate protocol slice.

# 2026-07-13 - APKG-Driven Node Cards v1

- Made installed APKG manifest/interface/editor metadata the authoritative source for package names, node type names, roles, sockets and field controls.
- Preserved an optional per-instance alias in BlueprintDocument node UI metadata while keeping package/type/version/IDs visible for audit.
- Removed OOB-specific package ID, version, path and product copy from the generic Studio startup path.
- Changed the node library to group every declared APKG node role dynamically and refresh templates immediately after install/upload.
- Status: Functionally Verified. C++ Engine 2/2, Python 26 passed with 1 intentional skip, UI 26/26, production build and real Chromium OOB E2E 1/1 passed.
# 2026-07-14 - OOB SHD Absolute Output Path v1

- Replaced the OOB SHD Writer demo field `relative_path` with APKG-defined
  `output_path` in plugin version `1.2.0`.
- Kept the capability in the domain output plugin rather than Framework Core.
- Added local-drive, system-directory, device-path, UNC, reparse-point,
  extension and overwrite safety gates.
- Studio continues to generate the field editor from installed APKG metadata.
- Fixed required-enum controls that visually selected their first item without
  persisting it; missing values now display `请选择…`, and Console diagnostics
  include the exact pin and field path.
# 2026-07-14 - ADL Recursive Interface Bind and Studio Field Tree v1

- Unified SDK typed codec and editor schema generation through one ADL
  `openocean_codec` description.
- Added recursive custom-object traversal, dotted Stable ABI leaf paths,
  structural groups, importance and expansion metadata.
- Studio renders nested groups while assigning sockets only to leaf fields;
  legacy flat APKG metadata remains readable.
- Migrated OOB Compute 1.4.0 to typed `Box`, receiver range/depth and angle
  contracts while retaining unsettled domain objects as explicit JSON leaves.
- See `当前/后M20开发日志/2026-07-14_ADL_Recursive_Interface_Bind_and_Studio_Field_Tree_v1.md`.
- Status: Functionally Verified. Framework 101/101, Python 28 passed/1
  skipped, Studio 33/33 plus production build, OOB 3/3 and real Chromium
  Compute -> SHD Writer 1/1 passed.

# 2026-07-14 - v0.0.1 Release Candidate Closure

- Froze further PBE expansion until the real OOB plugin chain is release-ready.
- Approved breaking pre-release cleanup: process_worker.v3-only product path,
  atomic plugin replace/uninstall, Studio preflight, clean SDK/APKG certification
  and a relocatable release directory.
- Historical v1/v2 product compatibility and fake demo paths are scheduled for
  deletion rather than indefinite preservation.
- Product worker resolution is v3-only; plugin replace/uninstall, Studio
  preflight, multi-field socket-edge rendering, clean external SDK/APKG
  certification, relocatable staging and real Chromium OOB -> SHD all passed.
- Verification: CTest 101/101, Python 28 passed/1 skipped, UI 32/32, UI build,
  OOB external tests 3/3 and real Chromium 1/1.
- Status: Functionally Verified; LCOV, sanitizer, MSVC matrix and 1h/8h soak
  remain explicitly uncertified. See
  [closure report](后M20开发日志/2026-07-14_v0.0.1_Release_Candidate_Closure_Report.md).
# 2026-07-16 - PBE-1 Card Control Outcome Routing

- 状态：Functionally Verified。
- 固化插件卡片 `In/Done/Failed` 控制出口和 Framework-owned Graph Failed 默认路由。
- 显式失败恢复成功后的运行终态为 `completed_with_recovery`。
- 设计：`宏大里程碑/PBE-1_Production_Blueprint_Engine/PBE-04_05_CARD_CONTROL_OUTCOME_ROUTING_DESIGN.md`。
- 验收：CTest 97/97、Python 31 passed/1 skipped、Studio 51/51、基础 Playwright 4/4、真实浏览器 4/4。
- 真实 OOB Hybrid 同时覆盖正常、跳过、默认 Graph Failed 与显式恢复；原始失败事实保留在 Snapshot/Trace/Report。
- LCOV、sanitizer、MSVC 与长时 soak 仍由 PBE-09 发行认证门禁处理。

# 2026-07-17 - PBE-09A Portable Alpha Release

- Status: Verified for `v0.0.1-alpha.1`; overall PBE-09 remains Implementing.
- Produced a self-contained Windows x86_64 ZIP with frozen FastAPI service,
  built Studio, copyable SDK and two bundled OOB APKG candidates.
- Verified official Installer `ensure`, recursive PE dependency closure,
  Unicode/space paths, real browser OOB Compute -> SHD Writer, RunSnapshot,
  Report, resource quiescence, graceful shutdown and relocated restart.
- Final ZIP: 83,211,248 bytes; SHA256
  `d14e43f601bad52f17d35a63ca9e6dc4179c42ab547ae2cefb19c3e8c5f62fe4`.
- Verification: CTest 97/97, Python 34 passed/1 skipped, Studio 52/52,
  external OOB 3/3 and portable browser E2E 1/1.
- PBE-09B still owns coverage/branch, sanitizer, MSVC, 1 h/8 h soak,
  public licensing and final Production Closure.
- Evidence: [PBE-09A report](宏大里程碑/PBE-1_Production_Blueprint_Engine/PBE-09A_PORTABLE_RELEASE_HARDENING.md)
  and [development log](后M20开发日志/2026-07-17_PBE1_PBE09A_Portable_Release.md).

# 2026-07-18 - Macro-Free Source-Linked Bellhop SDK Demo

- `OpenOcean-Framework-Core` now generates typed process workers and spec exporters from an ordinary C++ factory; SDK/public/generated plugin code no longer requires declaration macros.
- `OpenOcean-Bellhop` exports `OpenOceanBellhop::Model` and accepts model input directly from memory JSON.
- `OpenOcean-Framework-Plugin-Bellhop` directly compiles the pinned model submodule and uses the Official Builder to produce `bellhop_compute.apkg` and `bellhop_shd_writer.apkg`.
- The compute plugin publishes Framework-owned complex-field artifacts; the independent Writer validates the complete artifact contract and atomically publishes SHD output.
- Verification: Core CTest 97/97, plugin CTest 2/2, both APKG static checks, real compute smoke, and real Compute -> SHD E2E passed with quiescent final resources.
- Status: Source-model plugin slice Verified. Studio/Distribution identity migration and PBE-09B certification remain pending.
- Evidence: [development and audit log](后M20开发日志/2026-07-18_Macro_Free_Source_Model_Plugin_Architecture.md).


# 2026-09-13 - Functional Decomposition And Static Stability Audit

- Status: Implementing; functional decomposition and static audit completed in the development branch. Runtime tests, E2E, benchmarks and soaks are explicitly deferred by the user, not passed.
- Nine large Engine/SDK/Runtime/Process/AppHost/Service/Studio entry files delegate to domain implementations with explicit state ownership, private interfaces and module/tool manifests.
- Confirmed lock, transport-bound, stale-response and cleanup defects have fixes and unrun regression cases. Public formats and generic acoustic boundaries remain compatible; Process byte transport and owner cleanup diagnostics are additive C++ APIs.
- Evidence and unresolved SDK transaction/history/performance/platform risks: [audit index](后M20开发日志/2026-09-13_FUNCTIONAL_DECOUPLING_AUDIT.md). Current facts: [CONTEXT](../../../CONTEXT.md).
- Changes are committed separately for extraction, stability and integration. No Verified or Production Closed claim.

# 2026-09-14 - Typed SDK Authoring Follow-up

- Directional C++ port objects and Python function/bound-method/callable-instance interfaces reduce repeated string metadata. Private options use an explicitly selected registered type.
- Existing wire formats and managed execution paths remain unchanged. SDK compilation/static checks only; regressions unrun.
- [Scope, evidence and remaining string APIs](后M20开发日志/2026-09-14_TYPED_INTERFACE_FOLLOWUP.md).

## 2026-09-14：全局结构化接口审计

全仓对象 codec、路径/身份/请求类型化及兼容 DTO 已合入开发分支。新增候选审计账本与静态门禁；领域桥接同批升级。见[结构化集成证据](后M20开发日志/2026-09-14_STRUCTURED_INTEGRATION.md)。本轮只做编译、类型、静态及包构建；所有运行测试暂缓，不标记 Verified 或 Production Closed。


# 2026-09-15 - 后端性能与冗余设计静态审计

- 全后端范围候选扫描、关键路径人工核验：16 项问题/成本，区分 6 项 P1、10 项 P2 与待确认取舍。
- 模块门禁：12 modules，0 ownership/dependency violations。无实现改动；测试/压力/新增基准未运行。
- 复用前轮浏览器耗时并保存文件哈希；不把历史演示当作全后端性能证明。
- 未提交、未修复、不标记 Verified / Production Closed。
- 证据：[审计记录](后M20开发日志/2026-09-15_BACKEND_PERFORMANCE_AUDIT.md)。

# 2026-09-16 - P01—P10 性能缺陷修复

- 状态：Implemented and focused-verified；不是 Production Closed。
- 修复 volatile 控制回执、Trace 不可变热页、有界事件页/段索引/异步 writer、依赖闭包编译目录、
  共享不可变 callable 和轻量帧、Project checkpoint v3 历史段、Service 元数据/lifecycle 索引以及
  Studio 模板索引。
- 受影响 GCC Debug C++ 目标、聚焦 C++/Service/Studio 回归、Studio 生产构建、OpenAPI lock、
  12 模块门禁和结构化接口门禁通过。已知广泛回归失败与未执行的全量/压力/浏览器/
  模型/跨平台门禁均在记录中单独列出。
- 证据：[实施记录](后M20开发日志/2026-09-16_PERFORMANCE_REMEDIATION_IMPLEMENTATION.md)、
  [修复计划](后M20开发日志/2026-09-16_PERFORMANCE_REMEDIATION_PLAN.md)。

# 2026-09-18 - 分层函数蓝图、控制流与性能实施

- 状态：功能实现完成并通过本轮全量门禁；热运行性能和规模 P95 仍待修复/认证，不是 Production Closed。
- 项目函数蓝图区分 pure function / procedure，自动 Entry/Return，事务式签名迁移；Studio 支持函数钻取、面包屑和独立视图状态。
- ExecutionPlan v6 增加确定性 ParallelFork/Join、失败取消与 checkpoint；完整精确依赖闭包、callable 编译缓存、阶段计时和可选常驻 worker 同步落地。
- 完整门禁：Release/Debug CTest 各 110/110，pytest 224 passed/2 skipped，Vitest 108/108，标准 Playwright 5/5，真实 AppHost Playwright 2/2，OpenAPI/模块/边界/结构化接口通过。
- Release 基准：3 次预热、30 次热运行、10 次冷运行；冷 Framework P95 0.572 s 通过，热 Framework P95 0.820 s 未通过。
- 证据：[实施记录](后M20开发日志/2026-09-18_FUNCTION_BLUEPRINT_CONTROL_PERFORMANCE.md)。
