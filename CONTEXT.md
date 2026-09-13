# OpenOcean Framework current context

## 当前结论与边界

产品 `0.0.2-alpha.1`，分支 `feat/framework-0.0.2`。本轮基线 `c816af0`，最终行为源码 `a547dd0`。
大文件功能解耦与静态审计已落地；工作包状态仍为 **Implementing**。
**测试、E2E、基准和压力验收按用户要求暂缓／未运行。Verified: false；Production Closed: false。**
Linux GCC/Werror 原生构建、仓外 SDK 链接、Studio tsc/Vite、Python compileall、149 个 C++ 文件格式、12 模块边界与 8 个回归翻译单元语法编译通过。
这些检查只证明对应构建与规则，不证明运行稳定性。
当前提交与命令证据见[本轮审计索引](docs/framework/当前/后M20开发日志/2026-09-13_FUNCTIONAL_DECOUPLING_AUDIT.md)。

OpenOcean 是通用 Blueprint-style simulation framework。水声物理数据和算法仍在独立插件仓；
本轮不改变 SL/TL/NL/Receiver 等物理契约、单位、能力、缓存身份或来源格式。
长期约束：[AGENTS.md](AGENTS.md)；产品要求：[0.0.2 closure](docs/framework/当前/宏大里程碑/PBE-1_Production_Blueprint_Engine/INFRASTRUCTURE_002.md)。

资产 revision → 固定依赖闭包 → 数据／控制／调用图校验 → 不可变分层程序 → Runner／调用帧 → Artifact／State → Snapshot／Trace。
即时数据图无环，控制循环显式有界，插件嵌套可复用但禁止递归。运行阶段不能追随可变编辑图或新发布版本。

## 实际模块与组件结构

Core／Service／Studio／Distribution 保留四层职责。12 个 C++ 模块由
`cpp/modules/modules.json` 与各 `module.json` 定义：Foundation、Contracts、Identity、
Storage、Observability、Project、Compiler、Process、Runtime、Plugin Package、Plugin Execution、Application。
`openocean_core` 聚合模块对象。`cpp/tools/tools.json` 独立登记 9 个工具的源码、私有头和依赖。
CMake 与 `scripts/quality_gates/check_modules.py` 拒绝未知依赖、归属冲突、私有越界和依赖环；
`--changed` 输出受影响模块及测试。yaml-cpp 归 Foundation，libarchive 归 Plugin Package，SDK 保留实现依赖边界。

| 所有者 | 组件与状态边界 |
| --- | --- |
| Application / Engine | `cpp/src/app/engine/`：SessionService 独占编辑文档/revision，ProjectService 管句柄并委托 Project 事务，GraphEditor 预留并提交编辑，RunPreparation/PreparedRunFactory 解析并冻结 PreparedRun，RunService 拥有记录/线程/资源，ObservationService 只读，PluginService 协调维护 |
| Plugin Package | SDK spec/validation、codegen、build/composite build、archive/files、inspection/install、examples 独立实现；公开 sdk.cpp 为兼容入口 |
| Runtime / Observability | DAG 编排复用调度/激活；绑定、映射、缓存和 Snapshot 会话拆分；Trace recorder/codec/storage/query 分离 |
| Process / Plugin Execution | worker budget、lease、persistent session、bounded I/O 和 pool policy 分离；Python 分为规格、编解码、payload、声明和执行适配，OS 进程生命周期委托 Process |
| AppHost / Service | AppHost 领域命令与编解码共用 Engine；Service `services/engine/` 显式组装，共享单一 AppHost、仓库与会话事务协调；HostChannel 按进程 generation 拥有有界传输 |
| Studio | `studio/scratch/` 各领域 hook；资产会话编辑队列与 run_id 观察隔离；`api/client.ts` 兼容导出，领域客户端独立 |

详细职责图、锁规则和状态所有权表见审计索引。模块私有接口不安装到 SDK，不新建第二条 Runtime 路径。

## 当前契约与平台状态

| 契约 | 当前实现 | 本轮验证状态 |
| --- | --- | --- |
| REST / AppHost / ABI | v1，保留 package_execution_kind | C++/Service/Studio 编译与类型检查；真实跨进程契约回归未运行 |
| Package | v2，嵌套依赖锁；安装写事务串行化 | 编译/静态审计；闭包崩溃原子性尚不完整 |
| Worker | 普通 v3、simulation v4 | Linux 编译；故障和 Windows 回归未运行 |
| Identity / checkpoint | semantic_identity.v2；Hybrid v4、Language v1 | 格式保持；嵌套/取消/恢复回归未运行 |
| Shared Artifact | shared.v2，Linux shm_open/mmap、Windows mapping | 清理所有权修复；物理预算和平台运行验证未执行 |
| 运行资源 | 上限 4 runs、8 workers、512 MiB；完成后释放运行资源并保留历史 | 编译与静态审计；真实重叠、取消隔离与资源归零待运行 |
| 新增 C++ 能力 | Process one_shot_process.hpp；ResourceManager failed_cleanup_count / cleanup_status | 加法接口；Linux 编译及 SDK 仓外链接检查 |

Process 隔离承诺故障隔离及受管资源回收，不承诺抵御主动逃逸的恶意代码。
失败清理保持归属；Engine 发现无法完成资源清理时拒绝新运行，不能伪装成功。

## 并行工作包与交接

| 工作包 | 所属 / 状态 | 下一步 |
| --- | --- | --- |
| Engine / 项目运行协调 | Application；Implementing | 执行编辑/维护/运行并发、异常与暂停取消回归 |
| SDK / 安装 | Plugin Package；Implementing | 执行写锁/回滚回归；设计闭包崩溃恢复事务 |
| Runtime / Python / Process | Runtime、Observability、Process、Plugin Execution；Implementing | 嵌套状态与提交回归、资源失败/管道回归、平台检查 |
| AppHost / Service | Application 工具、Service；Implementing | 有界传输、故障 generation、真实契约验证 |
| Studio / API | Studio；Implementing | 过期响应/修订冲突回归和真后端浏览器流程 |
| 集成 / 文档 | 根构建、模块/工具清单、SDK 导出、事实索引；Implementing | 固定行为提交后恢复相应测试门禁 |

每包使用独立 worktree、分支和构建目录；根索引由集成负责人维护，各包审计保留在独立记录中。
实现、静态修复已经汇入开发分支，不意味着达到工作流状态 Integrated 或 Verified。

## 未关闭风险与后续门禁

- 本轮所有运行测试暂缓，历史通过数字不能认证新代码。包括运行状态、嵌套帧隔离、失败输出提交、checkpoint 身份和原子写失败，都必须重新运行相应回归。
- SDK 写者互斥不等于整个复合闭包的崩溃原子性；跨独立进程的安装与 Engine 活动运行之间尚无共享租约。部分 HotReload generation 回退和清理重试仍需事务协议。
- Engine 结束运行的元数据、诊断和每运行事件环保留到 Engine 生命周期结束；尚无自动历史淘汰。释放线程/worker/共享区不代表历史内存有全局上界。
- Service 全部 HTTP body/结果文件内存限制、Windows Job/继承管道和清理失败场景仍需完整验证。
- 标准 Trace 的历史磁盘开销约 35.6%，仍高于 5%；本轮未重测或宣称解决。
- 历史覆盖率仍未达门禁（修改行 75.322%、分支 39.664%、关键链 82.098%）；搬迁不豁免覆盖率，当前未生成新报告。
- Linux 最终 sanitizer/完整测试、Windows UCRT/MSVC/clang-cl、真 Service 浏览器 E2E、外部插件与干净发布物、1h/8h 稳定性均未完成本候选认证。
- Windows 8 小时验收由用户明确暂缓；本轮其余测试也暂缓，均不记为通过。Linux 干净产品 bundle 尚待完善。
- 外部依赖锁不变：插件 `bd6204e7e63bd6d70c0e980690173910d80d2d4d`，Field-RayMode 模型 `4d3cfdf225805579f554716c911b67f72c4b8f17`。本轮没有重新运行插件数值/执行认证。

[重构前历史证据快照](docs/framework/当前/后M20开发日志/2026-09-13_PRE_DECOUPLING_CONTEXT.md)保留原测试、覆盖率、性能与网络记录，均注明历史性质。
