# 分层函数蓝图、控制流与性能实施

日期：2026-09-18

状态：功能实现已完成并通过本轮全量门禁；部分性能门禁未通过，整体不是 Production Closed

提交：本记录随 `feat/structured-interfaces` 的分组提交进入现有 PR #1；最终提交身份以 Git 与 PR 为准

## 代码事实

- `function_blueprint` 成为项目内复用单元，区分 `pure_function` 与 `procedure`。创建时由后端生成唯一 Entry/Return。
- 公开签名使用稳定参数 ID、方向、schema、type、必填、默认值和签名版本。签名修改在项目事务内迁移调用点；删除或修改已连接参数会返回资产、节点、引脚和边诊断并回滚。
- Studio 从项目目录生成 `Language.Call`，支持双击钻取、面包屑返回、每资产视口/选择恢复。视图状态使用独立 GET/PUT，不进入 revision、execution digest、Snapshot 或 Undo/Redo。
- 节点卡保持紧凑；字段表单按选择/展开挂载；大图启用视口裁剪；端口折叠时保留真实 Handle。12 节点/15 连线 Munk 夹具和独立绘图面板均有回归。
- ExecutionPlan v6 增加 `ParallelFork` / `ParallelJoin`、稳定 branch ID、分支上下文、配对/可达校验、StateCell 冲突拒绝、失败取消、确定性发布与 checkpoint。v4/v5 继续可读。
- 编译准备遍历完整精确依赖闭包；callable 编译缓存按 execution digest、目录身份、版本锁和 compiler version 建键；Snapshot/Trace 增加缓存与阶段耗时。
- 进程池只复用声明 reset/health 能力的 worker；pool key 覆盖插件版本、ABI、节点、可执行文件、环境、协议和 generation；协议、超时、health/reset 失败销毁 worker并保留 one-shot。
- Service REST/OpenAPI 使用 `BlueprintLanguageContract`、`FunctionSignature`、`FunctionParameter` 以及结构化签名影响诊断；生成的 Studio client 与锁同步。
- Bellhop、Munk、RAM 仍是普通插件。Framework 没有水声模型 ID 特判，也没有改单位、坐标、采样或物理契约。

## 设计边界

- 数据平面仍是 DAG；循环只允许 Compiler 识别的有界控制回边。ForEach/While 的节点预算和 64 层运行调用深度继续生效。
- ParallelFork/Join 当前具备确定性语义和失败取消，但分支执行仍由确定性调度器串行推进；真正并发提交到 ResourceManager 尚未实现。
- 大结果的 ArtifactRef、2 MiB 预览限制和独立 PlotPanel 已落地；现有 Munk 热缓存中仍有大型 JSON 解析/摘要开销，不能把数据面优化标记为完成认证。
- 异步事件、无限流、长期事件处理、多人协作不在本轮范围。

## 验收命令与结果

- GCC Release：完整 build 通过；CTest 110/110，45.32 s。
- GCC Debug：完整 build 通过；CTest 110/110，78.21 s。
- Python：`224 passed, 2 skipped, 45 warnings`；使用当前 Debug AppHost、Builder 和 Mock Worker。
- Studio：Vitest 39 files / 108 tests 全部通过；TypeScript/Vite 构建通过，主 JS chunk 713.47 kB、gzip 224.63 kB 警告保留。
- 标准 Playwright：5/5；真实 Service/AppHost Playwright：2/2。
- OpenAPI lock 与重新生成通过；模块归属/依赖 12 modules、0 violations；架构边界 12 modules、0 violations；结构化接口 585 files、688 candidates、0 violations。
- Distribution 内部锁通过；`external_verified=false`。
- 导出 HTML 在本地 Chromium 检查主报告与 Munk 报告：无断链、重复 ID、脚本错误或桌面/手机整页水平溢出。
- 当前环境没有 `clang-format`，格式化门禁记为 skipped；未生成数值行覆盖率。

## Release 性能实测

同一 12 节点/15 连线、150,801 网格单元工作流执行 3 次预热、30 次热运行和 10 次冷运行。冷运行使用新 AppHost、隔离 workspace 和空 result cache；没有清空操作系统文件缓存。百分位使用 `(n-1)*q` 线性插值。

| 指标 | P50 | P95 | 门禁 |
|---|---:|---:|---|
| 热运行墙钟 | 1.129 s | 1.323 s | 观察值 |
| 热运行 Framework，扣 executor 并集 | 0.699 s | 0.820 s | **未通过** ≤0.350 s |
| 冷运行墙钟 | 5.336 s | 5.734 s | 观察值 |
| 冷运行 Framework，扣 executor 并集 | 0.562 s | 0.572 s | **通过** ≤1.000 s |
| 冷运行 Munk executor | 0.118 s | 0.150 s | 相对旧单样本 1.120×，未通过 1.100× |
| 冷运行 Bellhop executor | 1.804 s | 2.040 s | 相对旧单样本 1.117×，未通过 1.100× |

旧比较基线只有各一次 Release 冷运行，不是 P50/P95；因此两个 10% 回退判定保留为失败，同时标明证据强度有限。原始逐次数据在外部审计目录 `audits/performance-design-20260916/munk-latency-evidence.json`。

## 未完成项

- 继续把 Munk/Bellhop 热缓存中的大型数组迁移到 ArtifactRef，并避免命中结果缓存时解析/摘要整块 JSON，使热运行 Framework P95 降到 350 ms 内。
- 采集 500 节点/1000 边首个可交互画面与 input-to-paint 的 30 次 P95；现有证据只证明功能可用。
- 采集 10000 节点/50000 边闭包冷编译和单叶增量编译的规定 P95。
- 将结构化并行接入 ResourceManager 的真实并发预算并增加竞争、取消和 checkpoint 压力认证。
- 完成 sanitizer、覆盖率、压力/长时、Windows/macOS 和外部插件认证。
