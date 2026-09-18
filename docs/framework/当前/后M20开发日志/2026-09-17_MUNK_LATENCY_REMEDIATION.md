# Munk 工作流延迟定位与修复

日期：2026-09-17
状态：已实施并完成聚焦验证；未做压力、长时和跨平台认证

## 用户现象与结论

用户报告 Munk 计算本身很快，但通过 Framework 运行后墙钟时间远大于算法时间。
源码与运行记录证明这个判断成立：Munk 节点在配对冷运行中只需约 0.106 秒，
但演示服务误用了 GCC Debug AppHost，且普通 Studio 运行强制生成完整 Trace。
完整 12 节点图还包含 Bellhop 2D 求解、150,801 网格点的展示转换、缓存、
Snapshot、Report 和历史持久化，所以页面的总时间不是 Munk 公式的单节点时间。

## 配对冷运行

两次测量使用同一个项目拷贝、同一个插件库、空缓存、`write_report=true`、
`write_trace=false`，并从 `start_run` 提交开始轮询到 `completed`。

| 指标 | GCC Debug | GCC Release | 变化 |
|---|---:|---:|---:|
| 提交到终态 | 12.540 s | 4.499 s | -64.1% |
| Engine 资源记录墙钟 | 12.397 s | 4.382 s | -64.7% |
| Munk 节点 | 0.107 s | 0.105 s | 基本不变 |
| Bellhop 2D 节点 | 3.519 s | 1.615 s | -54.1% |
| 展示转换节点 | 3.455 s | 1.569 s | -54.6% |

证据位于本地隔离工作区 `.scratch/munk-debug-paired-iprq0g6c` 和
`.scratch/munk-release-fixed-4_ixlex1`。这些目录是未跟踪的运行证据，不是产品资产。

现场 Service 的缓存命中运行也做了运维核对：Debug 记录
`ui-manual-1789582178370` 从创建到终态为 5.995 秒；切换到 Release 后，
`perf-release-live-1789584093454` 为 1.191 秒。该对比反映当前演示环境，不代替
多轮 P50/P95 基准。

## 实施项

1. 50002 演示的 8765 后端已切换到 `bin/gcc-release/core/openocean_app_host`；
   前端端口和工作区保持不变。
2. Studio 普通运行默认 `write_trace=false`；Debug 运行仍显式开启 Trace。
3. Scheduler Trace 只记录 `ready/pending/running` 状态变化，不再每 10 ms
   重复写入相同心跳。聚焦回归确认 55 ms 单节点运行只产生 2 条
   `scheduler.ready_batch`。
4. Service 的普通/调试运行提交去掉了一次重复 `create_session`；
   `_sync_graph_or_sample_to_host` 仍保留唯一的会话存在性检查。
5. GCC 15 Release `-O3` 对 nlohmann/json 和 `std::variant` 的两类已知内联误报
   保留为 warning，其他警告仍由 `-Werror` 阻断，使优化 AppHost 可重现构建。

## 验证

- `cmake --preset gcc-release` 及完整 `cmake --build --preset gcc-release -j 4`
  在开启 `OPENOCEAN_WERROR=ON` 时构建通过。
- Release `test_dag_executor`：218 个断言、25 个用例通过。
- Release `test_sdk_store_write_lock '[linux]'`：10 个断言、1 个用例通过。
- Service 运行提交/对账：29 passed，2 个依赖库弃用警告。
- Studio 新增普通运行 Trace 默认值用例通过；`tsc --noEmit` 和 Vite 生产构建通过。
- 50002 `/api/health` 确认当前 AppHost 为 GCC Release；`/api/ops/resources`
  确认切换后无活动运行。

聚合 CTest 命令同时运行 `test_dag_executor` 和 `test_sdk_store_write_lock` 时，
DAG 通过；store-lock 的 3 个用例中 2 个通过，另 1 个在进入本次修改的
Linux 进程锁用例之前，因 `build_apkg_package(...)` 返回 false 失败。修改所在的
`[linux]` 用例已单独通过；报告不把该聚合 CTest 写成全通过。

## 仍未解决的性能边界

Release 已解决当前演示环境最大的配置性延迟，但冷运行仍为约 4.5 秒。
其中 Bellhop 和 150,801 点展示转换各约 1.6 秒。要继续降低冷启动，需要
专门设计 packaged Python 常驻 worker/进程池、大网格 Artifact 数据面和前端按需
预览。这些会改变进程生命周期、隔离、资源授权和缓存身份，本次没有在
缺少专项合同与失效/重启测试时冒险接入。
