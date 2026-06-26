# M16/M17 联合收口报告

日期：2026-06-26

目标代码仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`

## 1. 收口结论

M16 Declarative Mapping Engine 与 M17 Runner API 已完成当前验收口径。

本次文档收口只记录事实、提交索引、验收命令和后续边界，不新增代码功能。

## 2. M16 完成范围

M16 已完成：

- 声明式 mapping operation 契约：`rename/select/default_value/scale/offset`。
- Runtime mapping 解释器：执行 `select/default_value/scale/offset`。
- Blueprint Graph edge-level `field_bindings` 持久化。
- Compiler 优先读取 `edge.field_bindings`，保留 `CompileOptions.field_bindings` 兼容入口。
- 同一 edge 双来源 mapping 报 `OO-COMPILER-MAPPING-001`。
- Graph -> Compiler -> ExecutionPlan -> DAG Runtime -> materialized JSON -> RunSnapshot/cache E2E。

M16 暂缓项：

- `unit_convert`
- `slice`
- `reshape`
- `merge`
- `split`

上述能力后续必须通过 adapter、audited operation 或 M20+N semantic auditor 引入。

## 3. M17 完成范围

M17 已完成：

- `openocean::api::Runner`
- `RunnerRequest`
- `RunnerResult`
- `RunnerStage`
- `RunnerStatus`
- `Runner::compile()`
- `Runner::run()`

Runner 已封装：

```text
Blueprint Graph
  -> GraphCompiler
  -> ExecutionPlan
  -> RunContext
  -> DAGExecutor
  -> FileCacheStore
  -> RunSnapshot
```

Runner 已区分 request validation、compile failure、runtime failure、snapshot failure。

## 4. 提交索引

代码仓库：

- `5928746 feat: add M16.1 mapping operation contract`
- `502494e feat: implement M16.2 runtime mapping interpreter`
- `5bfb6eb M16 feat: persist declarative mapping on blueprint edges`
- `dde6ce7 M17 feat: add product runner API`

## 5. 验收结果

已执行：

```powershell
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_runner_api|test_graph_compiler|test_execution_plan_runtime" --output-on-failure
ctest --preset gcc-debug --output-on-failure
git diff --check
```

实际结果：

- `cmake --build --preset gcc-debug` 通过。
- M16/M17 定向回归通过。
- 全量 CTest 47/47 通过。
- 代码仓库 `git diff --check` 通过。

## 6. 下一节点

下一节点为 M18 CLI 与报告读取。

M18 必须遵守：

- CLI 调 Runner API。
- HTML report 读 RunSnapshot。
- 不绕过 Runner 私造执行链。
- 不读取临时日志作为报告事实源。
