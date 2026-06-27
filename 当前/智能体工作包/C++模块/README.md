# C++ Module Work Packages

These are the current M00-M20 work packages after the 2026-06-27 documentation reset. Archived historical packages are not current requirements.

Before editing any module, read:

1. `当前/CODE_FACT_BASELINE.md`
2. `当前/FRAMEWORK_CANONICAL_DESIGN.md`
3. `当前/ACCEPTANCE_STANDARDS.md`
4. `当前/HISTORICAL_MILESTONE_LEDGER.md`

The module files in this directory describe current scope and boundary. They are not invitations to resurrect old archived plans.

## Execution Order

```text
M00 -> M01 -> M02 -> M03 -> M04 -> M05 -> M06 -> M07
    -> M10 -> M11 -> M08 -> M09 -> M12 -> M13 -> M14
    -> M15 -> M16 -> M17 -> M18 -> M19 -> M20
post-M20: SDK Toolchain v1, Process Pool v1, M20+N acoustic domain plugins
```

## Module Index

| Module | Work package | Current status |
| --- | --- | --- |
| M00 | [Project Scaffold And Quality Gate](M00_project_scaffold_quality_gate.md) | Closed for framework scope. |
| M01 | [Core Datatypes](M01_core_datatypes.md) | Closed for framework scope. |
| M02 | [Schema And Plugin Manifest](M02_schema_plugin_manifest.md) | Closed with M19 version governance. |
| M03 | [Blueprint Graph](M03_blueprint_graph.md) | Closed with version and mapping facts. |
| M04 | [Pin Type System](M04_pin_type_system.md) | Closed for framework scope. |
| M05 | [Graph Compiler](M05_graph_compiler.md) | Closed with M19 propagation. |
| M06 | [DAG Runtime](M06_dag_runtime.md) | Closed for framework scope. |
| M07 | [Builtin Nodes](M07_builtin_nodes.md) | Closed for framework scope. |
| M08 | [Command Runtime](M08_command_runtime.md) | Closed; future pool use is separate. |
| M09 | [Python Worker Bridge](M09_python_worker_bridge.md) | Closed; future pool use is separate. |
| M10 | [Cache Fingerprint](M10_cache_fingerprint.md) | Closed with M19 facts. |
| M11 | [RunSnapshot Provenance](M11_runsnapshot_provenance.md) | Closed with version lock attributes. |
| M12 | [Control Flow](M12_control_flow.md) | Closed for framework scope. |
| M13 | [Payload Schema And Adapter Contracts](M13_payload_adapter_contracts.md) | Closed for framework scope. |
| M14 | [Domain Plugin Boundary](M14_domain_plugin_boundary.md) | Intentionally deferred. |
| M15 | [Plugin Editor And SDK Metadata Foundation](M15_plugin_editor_sdk_metadata.md) | Closed; SDK Toolchain v1 extends it post-M20. |
| M16 | [Declarative Mapping Engine](M16_declarative_mapping_engine.md) | Closed. |
| M17 | [Runner API](M17_runner_api.md) | Closed. |
| M18 | [CLI And RunSnapshot HTML Report](M18_cli_runsnapshot_report.md) | Closed. |
| M19 | [Version Governance And Safe Reload](M19_version_governance_safe_reload.md) | Closed for framework scope. |
| M20 | [E2E Regression Gate](M20_e2e_regression_gate.md) | Closed as framework gate. |

## Current Cross-cutting Rules

- SDK Toolchain is post-M20 plugin infrastructure, not M21.
- Process Pool is M08/M09 infrastructure backfill, not production Runtime integration yet.
- Acoustic algorithms are M20+N domain plugins, not M00-M20 framework blockers.
- Any claim of completion must cite the current acceptance gate and the relevant code/test files.
