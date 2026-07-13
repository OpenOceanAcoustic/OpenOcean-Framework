# Post-M20 Development Changelog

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
