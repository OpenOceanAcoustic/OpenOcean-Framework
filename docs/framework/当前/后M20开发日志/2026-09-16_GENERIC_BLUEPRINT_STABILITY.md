# 通用蓝图基础设施修复与聚焦验证（2026-09-16）

状态：Implementing。继续修复，不是全部交付，不标记 Verified / Production Closed。
本轮暂停 Domain-Marine 的增量开发，未修改该仓库；不改变模型、物理参数、示例网格或运行入口。
用户要求不进行全量大测试。本轮只运行选定的通用基础设施小范围回归；没有运行完整 CTest/pytest、浏览器 E2E、模型求解、压力/长测或 Windows 验收。现有前后端服务未重启部署。

## 本轮有代码证据的修复

| 问题及触发路径 | 影响与修改 | 主要位置 |
| --- | --- | --- |
| P1：状态查询在会话事务内等待 AppHost；相同运行并发轮询 | 控制请求受慢查询拖延。RPC 移到会话事务外，单运行观察采用非阻塞锁，发布前重读状态，终态不被旧响应覆盖；弱引用锁表不永久保留结束运行 | `service/openocean_service/services/engine/runs.py` |
| P1：运行提交超时或宿主失联被当作确定失败 | 用户重试可能产生重复副作用。未知结果保留 request_id、会话活动绑定及 reconciling；确定拒绝与通信不确定性分开，不自动重放 | 同上 |
| P1：multipart 在路由限额检查前写临时文件 | 超限请求已经占用磁盘。复用库解析器，在 part 数据回调检查单文件/总字节，限制字段、头部与整体分帧开销；失败关闭暂存文件 | `service/openocean_service/services/request_boundary.py` |
| P1：上传清理错误覆盖成功回执或原始失败 | 误导重试且丢失原因。保留原异常；成功响应附 cleanup_warnings；清理失败保留受管路径；路径限制为本次 uploads/staged 子目录 | `services/engine/plugins.py`、`routers/plugins.py`、`models/plugins.py` |
| P1：首次历史、事件及调试写入的父目录不存在 | AtomicFileWriter 不创建父目录，首次发布失败可使 Engine 停止准入。发布者创建自己的目录；读取器区分真实缺失和其他 I/O 错误 | `cpp/src/app/engine/run_history.cpp`、`cpp/src/io/read_text_file.cpp` |
| P1：普通 RunOptions 可以绕过 debug_id 历史检查 | 不同运行或重启后覆盖调试记录。共享准入检查、运行期间预留身份；失败准入回收预留 | `cpp/src/app/engine/execution.cpp` |
| P1：最新 checkpoint 或 canonical 工作文件损坏即无法恢复 | 尝试有效旧 checkpoint 后重放尾日志，逐项验证资产及哈希锚点；Workspace 按恢复入口打开。直接 ProjectStore::open 仍完整检查 canonical；保留损坏证据 | `cpp/src/project/project_workspace.cpp`、`project_store.cpp` |
| P1：取消到达提交边界，兼容节点先写输出后失败 | 不应发布的输出残留。批提交持数据锁检查取消；失败/取消删除声明输出，保留输入诊断 | `cpp/src/runtime/run_context.cpp`、`dag_executor.cpp` |
| P1：子激活拥有独立取消源；缓存/调度异常跳过活动计数释放 | 子进程延迟取消、运行悬挂或异步引用悬空。父子共享 RunControl；所有回调退出归还计数，异常退出先取消并等待已拥有回调；缓存异常转换为诊断未命中 | `node_activation_engine.cpp`、`dag_executor.cpp`、`runtime_cache.cpp` |
| P2：缓存写入、淘汰持索引锁做 I/O | 有界预留暂存额度；锁外计算摘要和写文件，独立发布锁协调容量；批量选择淘汰，锁外删除，失败保留索引所有权 | `cpp/src/cache/cache_store.cpp` |
| P2：端口及多个项目子资产可绕过单图预算 | 端口计入分析费用；项目调用闭包累计节点、边及分析预算，重复定义只计一次；检查共享取消和 deadline | `cpp/src/compiler/graph_index.hpp`、`blueprint_program_compiler.cpp` |
| P2：原子替换后未同步 Service 状态目录 | POSIX 同步父目录；不将此作为 Windows 持久性证明 | `service/openocean_service/state/memory_store.py` |
| P2：ResourceManager 在登记锁内创建/递归删除目录 | 复用 ScopedTempDir，拒绝带路径分隔符的前缀；清理独立串行，文件操作在登记锁外，失败记录继续归属原 manager，观察仅短暂读取登记表 | `cpp/src/resource/resource_manager.cpp` |
| P2：目录冷快照在发布锁内完整读取包 | 冷构建使用独立刷新锁，快照只在短发布锁内替换；运行完整性检查保持独立 | `cpp/src/plugin/package_catalog.cpp` |

缓存暂存目前最多 8 个并行写入，按 cache max_bytes 限额；旧 unlimited 配置采用有限 512 MiB 暂存上限。该内部上限还需要统一进 PerformancePolicy，不代表文件系统或进程 RSS 总上限。
ResourceManager 的 force_release_all 对本次捕获的登记快照生效；并发后续创建仍保留明确所有者，不被误删。安装/目录读仍由原插件库门禁协调。

## 实际验证

本机证据位于 `build/performance-evidence-20260916/`，日志不提交；`verification.json` 保存源码基线、工作树摘要、命令和输出摘要，不能用 HEAD 单独代表这个未提交工作树。

| 聚焦 C++ 回归 | 用例数 | 日志 |
| --- | ---: | --- |
| Cache 有界读取、并发写入及容量 | 7 | `cache-focused.log` |
| 项目恢复及 checkpoint | 3 | `project-focused.log` |
| 图/项目编译预算 | 3 | `compiler-focused.log`、`program-focused.log` |
| RunContext 暂停/取消及提交 | 6 | `runtime-focused.log`、`activation-focused.log` |
| DAG 失败输出、缓存异常、迭代依赖传播 | 3 | `dag-focused.log` |
| 父子激活控制隔离 | 1 | `child-control-focused.log` |
| 嵌套失败、取消、重复实例、checkpoint | 4 | `nested-focused.log` |
| 历史与身份 | 3 | `engine-focused.log` |
| 有界文本读取与 I/O 错误区分 | 2 | `io-focused.log` |
| SharedArtifact 验证、租约、预算及清理 | 4 | `artifact-focused.log` |
| CPU/I/O 队列及等待边界 | 3 | `pool-focused.log` |
| Mock worker 取消及预算等待回收 | 3 | `process-focused.log` |
| 目录前缀与并发清理所有权 | 2 | `resource-focused.log` |
| **合计** | **44** | 仅这些选择器，不是完整测试套件 |

Service 三个选定文件共 35 个用例通过，覆盖提交/轮询、有限传输、上传清理与父目录同步（`service-focused.log`）。Starlette TestClient 给出弃用警告；multipart 使用库私有扩展点，升级依赖必须重跑相关小范围回归。
嵌套 checkpoint 用例原先残留的 v4 期望更新为现有正式 v5；未改 checkpoint 版本或重新解释旧身份。初次失败不能作为通过证据，修订后的聚焦结果见日志。

原生构建、仓外 SDK 消费编译链接、Service 语法检查、Studio 类型/生产构建、OpenAPI 锁及模块/结构化候选门禁分别记录结果。Studio 输出到隔离目录，不覆盖演示服务；SDK 消费者未运行程序。没有 clang-tidy/cppcheck 完整静态分析、覆盖率、性能百分位或跨平台认证证据。

## 必须继续的缺口

完整 F01–F16 状态以 `audit/backend-performance-remediation.json` 为索引，全部仍保持 closed=false。下列问题尤其不能被上述回归掩盖：

1. **文件 Artifact 的提交所有权（F12，优先修复）**：`python_worker.cpp` 在工作进程返回且输出验证后调用 `invocation.release()`，早于外层调用帧提交。失败/取消可能留下未提交目录。需要受管暂存所有权跨激活/调用帧转移，失败清理、暂停 checkpoint 保留、成功历史发布分别处理。现有字节 payload 回滚回归不能证明文件回收正确；不能直接清目录而破坏暂停恢复或历史结果。
2. **嵌套计划复制（F16）**：Frame 仍复制并重写 ExecutionPlan，尚未改为不可变 callable 与独立地址投影。必须保留现有 checkpoint 地址和身份，不能机械移动实现宣称解耦。
3. **持久化索引**：缓存分片索引、Trace 文件偏移索引、原生历史分页/热缓存、项目 journal 分段索引尚未完成。Trace 仍验证全文件，不通过取消完整性校验换速度。
4. **预算及重试闭环**：跨外部包编译聚合预算、并发上传总磁盘预算、失败历史发布及未知提交的持久化对账、stdout 背压尚需完成。
5. **恢复与规模**：checkpoint 回退有 50,000 个候选上限，但缺少完整扫描 deadline/显式回退告警；历史摘要和 retired 身份集合仍有长期驻留成本；全部迁移崩溃情形尚未验证。
6. **目录与前端请求**：registry 仍每次读取，编译目录仍覆盖全库；逐节点轻量描述过滤和目录替换/过期响应验证未完整交付。

因此当前结论是“新增通用基础设施修复及聚焦回归通过，全部计划仍在实施”，不是“全部基础设施无缺陷”。冷/热打开及取消响应目标没有重新测量。水声领域契约恢复与否由后续用户范围决定。
