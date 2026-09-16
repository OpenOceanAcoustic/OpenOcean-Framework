# OpenOcean Framework 性能缺陷修复实施记录

日期：2026-09-16
状态：P01—P10 已实施并完成聚焦验证；生产认证未完成
基线：`feat/structured-interfaces`，HEAD `f30770e8f590`，加当前保留的未提交工作树改动

## 范围和边界

本轮实施来自 2026-09-16 源码审计的 P01—P10，修复控制通道前置 I/O、Trace
热页重复读取、无界事件尾、同步事件刷盘、无关插件目录解析、逐调用计划复制、
checkpoint 全历史重写、Service 全记录解码和缺少复合索引、Studio 重复线性查模板。

没有修改 Domain-Marine、声学物理字段、单位、坐标、采样、有效掩码或 float64 精度，
也没有通过删除运行历史、项目 journal、undo/redo 或诊断换取性能。

## 实施结果

| 编号 | 原缺陷 | 已实施的设计 | 主要证据 |
|---|---|---|---|
| P01 | 暂停/取消在送达 Engine 前等待普通持久回执 | 幂等控制命令使用 volatile policy，仍携带 request identity 和 host generation，未知结果不自动重放；Host shutdown 按 durable mutation 对账 | `command_receipts.cpp`、`run_interactive.cpp`、AppHost 控制契约测试 |
| P02 | 同一 Trace 的每个热页仍完整读文件并哈希 | 用 path、expected digest、大小、mtime 和文件系统对象身份（device/volume + inode/file-id）缓存已验证条目，热页按序号二分定位 | `trace_archive.cpp`；`test_trace_query` 45 个断言/7 个用例通过 |
| P03 | 归档事件从首段扫描且无 limit | 事件段记录序号范围；Engine、AppHost、Service、Studio 公共页都有 `limit/next_sequence/exhausted`，limit 范围 1—1000、默认 500；Service 不把 Host/归档错误伪装成内存成功页 | Engine 历史 171/2；范围恢复 32/3；Engine 门面 36/1；AppHost 门面 51/1；Service 故障传播回归通过 |
| P04 | 每个嵌套调用复制并改写完整 IR | `PreparedLanguageProgram` 共享不可变 callable 计划、节点索引、按目标节点的入边索引和预编码固定载荷；帧只投影当前边与局部状态，不逐激活扫描全边集 | Language Runtime 320/34；Hybrid 103/15；Program Compiler 690/10 |
| P05 | 编译目录覆盖全插件库且热命中复制 | 解析精确依赖闭包，按闭包身份缓存共享不可变编译目录，相关闭包内冲突仍拒绝 | SDK 包边界 19/2；Program Compiler 690/10；DAG Executor 214/24 |
| P06 | checkpoint 全量重写历史摘要，恢复排序所有 journal | v3 checkpoint 只保存序号、事务摘要和最新历史段摘要；历史段不可变、内容寻址、链式验证，每次仅写新增尾；v2 可读并在下次保存迁移 | Project Recovery 447/10，包括 34 次连续 checkpoint、每个后续段 1 条记录、锨点小于 512 B |
| P07 | 旧运行列表在筛选前解码所有 JSON | 兼容列表、游标列表和对账都使用有界元数据页，显式提供 `after/limit/next_cursor`；JSON 运行记录仍是事实源 | Service 性能/回执/对账/提交 50 个用例通过 |
| P08 | lifecycle 筛选没有匹配复合索引 | 新增 lifecycle/id 有序访问路径，保留无过滤 id 页 | Service 性能合同聚焦测试和 SQLite 查询计划断言 |
| P09 | Studio 每个节点两次线性查找模板 | 一次转换先以稳定 package/version/manifest-node 身份建索引，复用解析后模板 | `toReactFlow` 与 observation hook 精确测试 8/8；计数夹具 28,704 次比较降为 1,056 |
| P10 | 事件发布回调在执行线程同步提交 journal | 每个运行拥有有界、保序 writer；队列满时是可观察背压，终态发布等待已接受事件刷盘，写失败保留运行和资源归属 | Engine 历史/恢复/门面测试通过；AppHost 门面 51/1 |

## Tracer-bullet 命令与剩余风险

同一条聚焦命令用于新回归的 red/green 循环。实施过程中确认了修复前回归失败，
下表只记录可重现命令和最终 green 结果；没有保留的原始 red 终端输出不补写失败数字。

| 缺陷 | red/green 聚焦命令 | 最终 green | 剩余风险 |
|---|---|---|---|
| P01 | `OPENOCEAN_APP_HOST=$PWD/bin/gcc-debug/core/openocean_app_host PYTHONPATH=service .venv/bin/pytest -q service/tests/test_command_receipts.py service/tests/test_local_control_channel.py` 及 `build/gcc-debug/cpp/test_openocean_app_host "[contract]"` | Service 控制/回执 12 个用例和 AppHost 合同用例通过 | 没有真实慢 fsync 的 P95/P99，也没有跨平台断线/重启压力 |
| P02 | `build/gcc-debug/cpp/test_trace_query` | 45 个断言/7 个用例通过；包括同尺寸、恢复 mtime 的原子替换 | 冷读仍需完整验证；未测缓存抖动、大 Trace RSS 和长时文件替换 |
| P03/P10 | `build/gcc-debug/cpp/test_openocean_engine "[app][performance][history]"` 与 `build/gcc-debug/cpp/test_openocean_engine "[unit][app][scoped-recovery]"` | 171/2 和 32/3 通过 | 未做高频事件压力、长时段数量、多重损坏组合和查询内存认证 |
| P04 | `build/gcc-debug/cpp/test_blueprint_language_runtime` 与 `build/gcc-debug/cpp/test_hybrid_token_executor` | 320/34 和 103/15 通过 | 超深/并发调用、长时暂停恢复和驻留内存峰值未做压力认证 |
| P05 | `build/gcc-debug/cpp/test_openocean_engine "Compile catalog is scoped*"` 与 `build/gcc-debug/cpp/test_sdk_package_boundary` | 闭包用例 5 个断言、SDK 19 个断言通过 | 大包库冷启动、频繁失效和目录发布锁竞争未做规模测量 |
| P06 | `build/gcc-debug/cpp/test_project_recovery` | 447 个断言/10 个用例通过 | 超长项目墙钟/I/O、迁移途中崩溃注入和跨平台持久性未认证 |
| P07/P08 | `.venv/bin/pytest -q service/tests/test_backend_performance_contracts.py` | 14 个用例通过；稀疏 lifecycle 夹具低于 500 VM steps，修复前基线 2083 | 真实大历史状态分布、索引重建竞争和长时 SQLite 增长未测 |
| P09 | `cd studio && npx vitest run src/blueprint/toReactFlow.test.ts` | 6 个用例通过；身份读取 28,704 降至 1,056 | 未测真实浏览器大图帧时间、DOM 成本和目录替换的过期响应组合 |

## 最终验证

本记录只报告实际执行的命令和结果。

- GCC Debug 受影响 C++ 目标在 `-Werror` 下构建通过。
- C++ 聚焦：Trace Query 45/7；Language Runtime 320/34；Hybrid 103/15；Program Compiler
  690/10；SDK Package Boundary 19/2；DAG Executor 214/24；Engine 历史与范围恢复 203/5；
  AppHost Facade 51/1；独立控制合同 31/1，均通过。
- Project 聚焦：Asset Contracts 23/3、Asset Lifecycle 22/3、Asset Registry 23/4、Recovery
  447/10、Store 46/5、Transaction 49/4，均通过。
- Service：使用当前构建的 AppHost 运行性能合同、回执、对账和提交失败四个文件，
  50 passed，2 个依赖库弃用警告。
- Studio：`toReactFlow` 和 `useRunObservation` 精确用例 8/8；`npm run build` 通过，
  Vite 报告主 JS chunk 703.38 kB（gzip 221.81 kB）的大块警告。
- 契约：OpenAPI 导出与 Studio lock 一致；模块门禁报告 12 modules、0 ownership/dependency
  violations；结构化接口扫描 672 个候选、0 violations；`git diff --check` 通过。

## 已知失败和未执行门禁

下列结果不被聚焦通过掩盖：

- Studio 广泛 `npm test` 当时运行全 `src`，共 100 个用例中 11 个失败，分布于 6 个文件；
  本轮受影响的精确用例通过。
- `test_execution_plan_runtime` 的 41 个用例中 7 个现有 M16 映射用例失败，共 14 个断言；
  本轮 Language/Hybrid 精确目标通过。
- Trace Recorder 有一个现有错误码差异：畸形 body 实际返回 `IoError`，用例期望
  `CacheCorrupt`；Trace Query 的 6 个用例通过。
- AppHost 广泛 `[facade],[contract]` 标签共 4 个用例，3 个通过；现有 backend socket
  模板场景缺少 `input::lhs`，121/122 个断言通过。
- AppHost interactive 现有畸形 JSON 场景期望 `JsonSyntax`，当前返回 `InvalidArgument`，该用例
  36/37 个断言通过；新增的 durable shutdown 在独立 structured 场景 25/1 通过。
- FastAPI Ops 广泛用例的旧对账期望要求把 Host 未确认的运行列为已对账；当前保留
  `reconciling` 而不伪造终态，因此该广泛用例 1 个失败。
- 未执行全量 CTest、全量 pytest、全量 Vitest、真实浏览器产品 E2E、压力/长时、
  ASan/UBSan、行/分支覆盖率、真实模型求解、Windows/macOS 认证。
- Distribution 内部锁文件通过，但外部插件集成状态为 `external_verified: false`。
- Studio `check:api` 的 lock 检查和类型生成成功，连续生成的 SHA256 不变；该聚合脚本最后的
  `git diff --exit-code -- src/api/generated.ts` 按 HEAD 比较，对未提交的预期契约更新返回 1。

因此本轮的可支持结论是“P01—P10 实施与聚焦验证完成”，不是“全仓回归通过”、
“已证明 P95/P99”或“Production Closed”。

## 产物

- 计划：`2026-09-16_PERFORMANCE_REMEDIATION_PLAN.md`
- 机器可读账本：`audit/backend-performance-remediation.json`
- 独立 HTML：`audits/performance-design-20260916/OpenOcean-Framework-性能审计与模块设计.html`
- 证据 ZIP：`audits/OpenOcean-Framework-审计证据-2026-09-16.zip`
