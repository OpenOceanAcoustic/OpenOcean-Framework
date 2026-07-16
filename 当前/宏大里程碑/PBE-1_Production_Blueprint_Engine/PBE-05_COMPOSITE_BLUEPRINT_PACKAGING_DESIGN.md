# PBE-05 复合蓝图 APKG 设计

日期：2026-07-16
状态：Implementing

## 1. 目的

本切片连接 PBE-04 混合控制流、PBE-05 蓝图语言与现有插件基础设施，使用户能够将插件节点、Adapter 和 Framework Flow 节点组成的工作流重新封装为一个可安装、可递归组合的普通节点：

```text
Workflow / Function Blueprint
  -> public interface binding
  -> Official Builder
  -> composite .apkg
  -> Installer / Plugin Store
  -> Studio Node Template
  -> CallFrame execution
```

复合包不新增进程包装。内部进程插件继续使用 Stable ABI；ExecutionToken 始终由 Core 持有。

## 2. 已拍定决策

- 节点角色继续使用 `algorithm/adapter/source/sink/visualization`；复合性由 `execution.kind=blueprint_program` 表达。
- 复合节点通过 PBE-05 CallFrame 调用，不静态摊平内部图。
- 默认包只保存精确依赖锁；Builder 可选择将递归依赖 `.apkg` 内嵌为离线 bundle。
- Installer 将递归包验证并规范化到 plugin store；Runtime 不从嵌套 ZIP 直接执行。
- 已安装 `.apkg` 不可修改。Studio 的编辑操作自动派生项目工作副本，再生成新版本或新 plugin id。
- YAML 只作为可选 authoring 输入；包内运行事实使用 canonical Blueprint JSON。

## 3. PackageSpec v2

`openocean.plugin_package_spec.v2` 保持读取 v1，并新增：

- `PackageExecutionKind::blueprint_program`。
- 根 Blueprint Asset 路径、content digest、execution digest 和最大调用深度。
- public input/output/exec pin 到内部 Entry/Return pin 或字段路径的显式映射。
- 依赖项的 plugin id、精确 version、package digest 和 interface hash。
- 规范化 dependency lock、许可证清单和可选 bundled package 清单。

内部循环索引、临时 payload、私有 StateCell 和未显式导出的 Artifact 不得成为公共接口。

## 4. 依赖与安装

逻辑依赖允许递归组合，但必须形成无环 DAG。Builder 默认只记录锁定引用；bundle 模式收集依赖闭包并内嵌子 `.apkg`。Installer 在隔离 staging 中递归执行 APKG Validator，通过后才原子安装根包和缺失依赖。

安全边界：

- 最大递归深度 16、最多 256 个包、聚合解压预算默认 2 GiB。
- 拒绝 Zip Slip、符号链接、设备路径、digest 冲突、interface hash 漂移和依赖环。
- 同一 plugin id 的不同版本可以共存；每个调用点必须精确绑定版本和 digest。
- 已存在的同版本同 digest 包复用；同版本不同 digest 必须失败。

## 5. 编译与运行

installed composite resolver 读取根 Blueprint Asset 和 dependency lock。BlueprintProgramCompiler 生成 CompositeCallSite，并在外层节点激活时创建子 CallFrame 与 ContextAddress。

执行规则：

- 输入按值或 ArtifactDescriptor 传入。
- 内部 Dataflow/Hybrid 图继续由 Runner 和 Core Runtime 执行。
- 内部进程插件只接收 PayloadEnvelope 和 ArtifactDescriptor，不接收 ExecutionToken。
- CallFrame 成功后一次性发布公共输出；失败、取消和异常回滚待提交输出与状态。
- Checkpoint 保存外层 continuation、内部 CallFrame 和 token 队列，并校验包、依赖、Blueprint 和 Plan digest。
- 最大运行调用深度 64；直接或间接递归调用默认拒绝。
- 只有纯、确定且无副作用的复合函数允许函数级缓存。

## 6. 产品接口与 Studio

Engine、AppHost 和 FastAPI 提供 inspect、dependency graph、derive、build 和 validate 五类复合包操作。前端不解析 dependency lock，也不自行写 ZIP。

Studio 默认将复合包显示为一个普通节点。双击可进入只读内部图；选择编辑时自动派生项目工作副本。递归面包屑展示调用层级，构建面板要求显式填写 plugin id、version、输出路径和 bundle 策略。构建结果必须通过 APKG Validator 后才能安装。

## 7. 审计与验收

RunSnapshot、Trace、Report 和 cache identity 必须记录根包及完整依赖闭包的版本、digest、interface hash、CallFrame 和公共绑定事实。

最终产品门禁使用 OOB Compute、SHD Writer 和 Branch 组成 `OOB Pipeline.apkg`，在空 plugin store 中完成 bundle 安装、拖入单节点、运行、导出 SHD、展开 Trace 的真实浏览器闭环。

覆盖率和 sanitizer 未完成前，本切片不得标记为 Production Certified。

## 8. 2026-07-16 实现事实

当前代码已经完成以下能力：

- PackageSpec v2 可表达 `blueprint_program`、资产闭包、公共端口绑定、精确依赖锁和可选依赖 bundle。
- Official Builder 可从项目根资产生成不可变复合 `.apkg`，并复用 APKG Validator；Studio 和 FastAPI 不自行写 ZIP。
- Installer 可递归验证 bundled dependency，并在提交前拒绝依赖环、版本摘要冲突和 interface hash 漂移。
- installed composite resolver 可递归编译 A -> B -> C 复合调用链；内部 Blueprint 保持 CallFrame 边界，不静态摊平成外层图。
- Engine 在运行复合节点前按 `plugin_id + version + package_digest + interface_hash` 装配锁定的进程/CLI executor。
- CallFrame 保存节点固定 payload；内部进程插件继续只接收 Stable ABI PayloadEnvelope 和 ArtifactDescriptor。
- Engine、AppHost、FastAPI 已提供 inspect、dependency graph、derive、build 和 validate 高层契约。
- Studio 已提供复合包检查、依赖事实查看、派生到项目、从当前项目资产发布新包、安装与双击检查入口。
- RunSnapshot 同时记录根复合包事实、dependency lock digest 和确定性排序的逐项依赖 `plugin_id/version/package_digest/interface_hash`；DAG 与 Hybrid 两条 Snapshot 路径一致。

## 9. 功能门禁证据

2026-07-16 验证结果：

- `cmake --build --preset gcc-debug`：通过。
- `ctest --preset gcc-debug --output-on-failure`：97/97 通过。
- `python -m pytest py/tests -q`：30 passed，1 skipped。
- `npm --prefix ui run test`：14 files、40 tests 通过。
- `npm --prefix ui run build`：通过；保留前端 chunk 大于 500 kB 的非阻塞告警。
- `npm --prefix ui run test:e2e`：4/4 通过。
- `npm --prefix ui run test:e2e:real`：2/2 通过。

真实浏览器证据包含两条独立链路：

1. 原始 OOB Compute -> SHD Writer 双插件数据流仍能导出真实 SHD，证明兼容性未回退。
2. Studio 将同一 OOB 工作流发布为 `openocean.project.oob.pipeline@1.0.0`，安装后以单个 `Composite.Run` 节点经 CallFrame 执行，导出真实 SHD，并在 Snapshot 中审计根包与两个内部插件依赖，在 Trace 中产生运行事件。

## 10. 未完成认证项

- 尚未执行本切片新增代码 line coverage >= 95% 与 branch coverage >= 90% 的 LCOV 认证。
- 尚未执行 clang-cl ASAN 与 WSL UBSAN 认证。
- 尚未完成大规模递归依赖图、长时间运行和发行环境兼容矩阵认证。
- Studio 已支持只读检查和派生编辑入口，但递归面包屑、复合内部图完整可视化调试仍属于后续产品体验增强。

因此本切片状态保持 `Implementing / Functional gates passed; certification pending`，不得标记为 `Verified` 或 `Production Certified`。
