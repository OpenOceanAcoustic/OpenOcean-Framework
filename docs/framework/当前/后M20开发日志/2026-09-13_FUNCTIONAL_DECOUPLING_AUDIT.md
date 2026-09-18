# 大文件功能解耦与稳定性静态审计

状态：**Implementing**。交付结论限定为“职责解耦和静态审计完成”。
本轮基线 `c816af0`，实现汇入 `feat/framework-0.0.2`，提交区分职责提取、行为修复、构建集成及格式清理。
**测试／E2E／基准／压力验收暂缓、未运行；不标记 Verified、Integrated 或 Production Closed。**
历史测试和旧覆盖率不能认证本轮重构。最终行为源码提交：`a547dd0`（Engine 固定准备边界：`3ee300a`）。精确命令退出状态见下方证据索引。

## 范围与兼容

保留单仓 Core／Service／Studio／Distribution，保留 12 个 C++ 模块。
公开 REST/AppHost、APKG、Trace、身份及执行语言格式不变；新增 Process 一次性字节传输 API，
以及 ResourceManager 的所有者清理状态查询。Service 取消返回遵循后端实际状态：请求接受后仍可能为 running，
最终 cancelled 必须等待后端确认。这是消除虚假终态，不新增协议版本。

本轮属于通用基础设施，没有新增水声数值、物理数据字段或算法判断；SL/TL/NL/Receiver 的单位、坐标、
schema、能力声明、采样、映射身份及来源语义保持原有边界。未声称数值认证。

## 九个入口的实际职责

| 入口 | 基线行数 | 当前行数 |
| --- | ---: | ---: |
| `cpp/src/app/openocean_engine.cpp` | 5001 | 422 |
| `cpp/src/plugin/sdk.cpp` | 4597 | 651 |
| `cpp/tools/openocean_app_host/main.cpp` | 2589 | 73 |
| `cpp/src/runtime/dag_executor.cpp` | 2677 | 907 |
| `cpp/src/python/python_worker.cpp` | 2140 | 447 |
| `cpp/src/process/process_pool.cpp` | 1695 | 284 |
| `service/openocean_service/services/engine_service.py` | 1193 | 304 |
| `studio/src/studio/ScratchStudio.tsx` | 1476 | 477 |
| `studio/src/api/client.ts` | 1092 | 8 |

以上行数仅用于定位集中点；验收依据是下面的状态所有权与接口。生成和第三方源码不纳入治理。

| 领域 | 实现位置与独立职责 | 入口保留职责 |
| --- | --- | --- |
| Engine | `cpp/src/app/engine/` 的 sessions、project registry/transactions/history/recovery、editor nodes/connections/controls/fields、preparation、execution、plugins、observation | 公开 API 转发、组件组装、资产便捷入口及生命周期 |
| SDK | `cpp/src/plugin/sdk_*`：spec、validation、codegen、files、archive、package/composite build、inspect、install、examples | 兼容公开入口，内部接口归 Plugin Package |
| AppHost | `cpp/tools/openocean_app_host/`：options、command_dispatch、graph/project/run/session handlers、codecs、interactive/scenario、workspace | 启动、运行模式选择与退出；两种模式共用命令派发 |
| DAG | `cpp/src/runtime/dag_*`：binding、mapping、cache、activation、snapshot、registry | DAG 调度编排，复用 Scheduler 与 NodeActivationEngine |
| Python | `cpp/src/python/` 环境/规格、codec、payload、declarations/support 与适配 | Python 执行入口；OS 创建/管道/终止全部交给 Process |
| Process | `cpp/src/process/` budget、lease、policy、persistent_worker、bounded_worker_io、one_shot_process | 池注册、调度与生命周期入口 |
| Service | `service/openocean_service/services/engine/` 各领域服务，`adapters/host_channel.py` 拥有进程 generation 传输 | 依赖组装与兼容方法；删除未使用的第二个 background run 协调方法 |
| Studio | `studio/src/studio/scratch/` 资产/图编辑、项目、复合包、插件、运行观察、调试、日志 hooks | 页面布局、现有组件组合、图加载与运行准备 |
| API | `studio/src/api/` authoring/projects/plugins/runs/debug/observation/contract，http 共享传输 | client.ts 兼容导出 |

## 职责与状态图

```mermaid
flowchart LR
  UI[Studio 资产会话 / run_id 观察] --> HTTP[Service 领域组件]
  HTTP --> HOST[唯一 AppHost adapter / generation channel]
  HOST --> F[Engine 门面]
  F --> S[SessionService 编辑状态]
  F --> P[ProjectService 句柄]
  P --> PT[Project 事务]
  F --> E[GraphEditor 编辑预留 / 提交]
  E --> S
  F --> R[RunService 准入 / 控制 / 资源]
  S --> SNAP[捕获的资产与绑定]
  SNAP --> PREP[运行准备 / Compiler / 依赖锁]
  PREP --> PLAN[PreparedRun 不可变执行输入]
  PLAN --> RUN[Runner / Runtime]
  R --> RUN
  RUN --> PROC[Process worker / lease]
  RUN --> ART[Artifact / ResourceManager]
  R --> VIEW[只读状态 / 事件切片]
  VIEW --> OBS[ObservationService]
  F --> PKG[PluginService 维护占用]
  PKG --> SDK[SDK 独占写事务]
```

| 状态所有者 | 独占状态 | 跨组件输入 / 发布边界 |
| --- | --- | --- |
| SessionService | 文档、revision、content digest、绑定、incarnation、编辑/事务占用 | scoped SessionEdit 捕获并预留；提交比较 owner、incarnation、revision/digest；解析和编译在注册锁外 |
| ProjectService | 项目句柄注册表 | 复制 owning handle 后在项目锁下委托既有 ProjectWorkspace；不复制事务日志实现 |
| RunPreparation / PreparedRun | 捕获资产的解析结果、编译计划、执行配置及执行器生命周期 | 执行只消费固定输入；不保留可写会话注册表或跟随新发布依赖 |
| RunService | run_id 历史、线程、controller、资源账本、准入与维护占用 | 注册锁保护登记与终态；线程 join、Snapshot 和资源清理锁外；结束释放自身资源后保留查询历史 |
| ObservationService | 无可写运行注册表 | 状态副本、按序列截取的事件、const DebugController；不拷贝全事件历史做普通 status |
| PluginService | scoped 维护占用；Engine 共享/独占库访问协调 | 安装前排斥活动运行；锁外文件操作；SDK OS 文件锁排斥其他安装/卸载写者 |
| SDK install | 当前事务暂存路径、写锁与回滚责任 | 失败只处理自己拥有的路径；递归安装/回滚复用 guard；文件提交失败保留阶段诊断 |
| Process budget / lease / session | 各自拥有 permit/fair ticket、归还/健康状态、一个 worker 的句柄/管道/协议 | 池中选择与计数后锁外清理；错误 worker 不复用；清理失败保留账目 |
| DAG Snapshot session / Trace recorder | Snapshot builder/恢复记录/事件接收器；Trace 队列/锁/计数 | 编码、查询、持久化分别委托领域单元 |
| Service | 共享 AppHost、FileBackedStateStore 与 SessionTransactions | run 状态查询/控制按所属 session 串行发布；旧捕获记录重新载入；后端丢失不自动重放 |
| Studio | 每资产会话的编辑队列/revision；每运行的观察与取消代数 | 旧请求取消或按 generation 拒绝；调试/Artifact/导航结果不得覆盖新身份 |

注册表锁不是文件事务锁。Engine 同步规则为预留 → 锁外工作 → 条件提交 → scoped 释放。
Plugin 库共享锁与 Project 锁顺序避免“独占库锁 → 项目锁”和“项目锁 → 共享库锁”互等。
跨进程 SDK 写锁不等于跨进程运行租约，见剩余风险。

## 已确认问题与修复

表内“修复”均指代码已实现，**待执行回归**；编译不证明竞争、故障或稳定性行为。

| ID / 严重性 | 原触发路径及影响 | 修复位置 / 待执行回归 |
| --- | --- | --- |
| E01 高 | 全局注册锁内安装、目录操作或等待阻塞无关会话/观察；维护与运行可能交错 | `engine/plugins.cpp`、`execution.cpp`：维护预留、共享库读锁/安装独占锁、锁外工作；Engine maintenance/admission 回归 |
| E02 高 | 锁外编辑没有身份预留，旧结果可能覆盖新 revision 或已复用的 session | `sessions.*`、`session_types.hpp`、editor/project 文件：SessionEdit 与 incarnation、revision/digest CAS；三个 edit-reservation 用例 |
| E03 高 | 重用已结束 run_id 覆盖含 joinable thread 的记录可能 terminate；结束线程持有资源直到析构 | `execution.cpp`：运行 ID 不复用，锁外回收完成线程，历史与运行资源分离；run-identity 用例 |
| E04 高 | 线程启动/执行异常遗漏准入释放；清理失败可继续以成功终态准入 | `execution.cpp`、`run_resources.cpp`：异常安全预留、noexcept 线程入口、紧急失败事实、资源所有者检查、cleanup_fault 拒绝新运行；故障注入与并发回归待执行 |
| E05 高 | paused cancel 在注册锁内读写 Snapshot；与新编辑或运行冲突 | `execution.cpp`：checkpoint_transition 和 session 事务占用；锁外持久化，scoped 释放；暂停取消及身份回归待执行 |
| R01 高 | shared store shutdown 为收集待释放映射而分配内存，清理路径可能再次失败 | `shared_artifact_store.cpp`：逐个提取 map node handle 后锁外清理；禁止分配的 shutdown 回归（独立测试目标） |
| R02 高 | ResourceManager 删除失败却清空所有权，无法重试、资源观测虚假归零 | `resource_manager.cpp`：保留失败路径及计数，owner cleanup_status；Engine 按所属资源状态判定，不用全局计数猜测当前运行 |
| P01–P09 高/中 | 池锁内 kill/join，launch/ticket 遗失，fork 后分配，管道线程异常，Windows 阻塞写，key 碰撞与 EOF 超限 | [Process 专项](2026-09-13_PROCESS_PYTHON_DECOUPLING.md)列出逐项位置、影响与五类待执行回归 |
| SDK01–SDK05 高 | 共享 staging 删除、固定 tmp 冲突、损坏 registry 被覆盖、回滚错误被忽略、独立安装写者相互覆盖 | [SDK 专项](2026-09-13_SDK_RUNTIME_DECOUPLING.md)：AtomicFileWriter、所属暂存、严格 registry、回滚诊断、Linux flock / Windows LockFileEx；异常/进程死亡/嵌套回滚用例未运行 |
| T01 中 | Trace 只检查读取前 file_size，文件增长绕过内存上限 | `trace_storage.cpp`：读取时逐块计费并检查非 EOF 错误；上限/损坏流回归未运行 |
| H01–H09 高/中 | NDJSON 换行前无界分配、输出排队、故障通知阻塞、旧进程响应污染、会话锁滞留、过期 UI 覆盖 | [Product 专项](../../../../service/DECOMPOSITION_AUDIT.md)：传输/generation/队列/hooks 回归未运行 |
| H10 高 | 后端实际 unknown-run 为 InvalidArgument+run_id，旧 Service 只处理 FileNotFound，运行可永久显示 running | `services/engine/runs.py` 精确识别实际错误三元组，发布 reconciliation_required 失败并释放匹配绑定；参数化真实诊断回归 |
| H11 高 | 取消请求刚接受就保存 cancelled，使后续同步提前返回并永久遗留 active_run_id | 同文件：请求后查询后端事实，不提前宣布取消；取消确认回归断言保持活动直到后端终态 |
| H13 高 | 普通/调试/恢复运行在 mkdir、图同步或主机提交异常后遗留 running 记录；恢复可能覆盖另一活动绑定 | `services/engine/runs.py`：仅在提交接受前 scoped 发布失败、保留未知外部副作用事实；接受后观察错误不伪造运行失败；三个入口故障与绑定隔离回归 |
| H12 高 | 旧 run 副本或 paused 查询覆盖终态/另一运行的会话绑定 | 同文件与 transactions.py：按 session 串行查询/控制、锁内重读记录、仅更新匹配绑定；旧副本/旧 paused 用例 |

## 嵌套与持久化审计边界

Runtime 绑定、缓存及 Snapshot 会话的职责提取保留既有调度/激活/调用栈实现，没有再造解释器。
运行身份、帧局部状态、失败输出提交、取消传播、checkpoint 身份验证的现有回归保留，
新运行不读取可变 Session 注册表，资源按 run owner 回收。`PreparedRunFactory` 在准备期完成普通/复合计划编译；
`PreparedRun` 独占 const request/plan、执行器注册表和资源生命周期，执行单元没有 Project/Session/RunRecord 访问权。
Runner 请求检查提取为 Application 私有实现，保持错误优先级；新增固定计划生命周期与编译拒绝回归，未运行。静态审阅没有提供这些行为的新运行证据。
完整嵌套失败/取消/恢复、不同实例状态不串扰、失败输出不发布和原子写失败都必须在恢复测试后重新执行。

## 构建与私有依赖

`cpp/modules/*/module.json` 唯一归属所有源码/私有头/测试；`cpp/tools/tools.json` 独立拥有工具源码。
`OpenOceanModules.cmake` 与 `OpenOceanTools.cmake` 由清单驱动，不包含 `.cpp`，未知依赖与工具头循环即使配置关闭该工具也失败。
边界脚本检查私有跨模块/工具引用、重复归属、未知测试及影响集；新增规则回归只语法检查，未运行。
yaml-cpp 和 libarchive 从全局 BuildSettings 移到实际模块私有实现依赖；仓外 SDK Config 同步 LINK_ONLY 依赖。
23 个 Engine 实现单元清除了继承自原大文件的无关 includes，函数体不变；不能通过聚合 Core 链接掩盖独立模块依赖。

## 验证命令与证据

证据目录：`/mnt/repo/ly/OOA_Framework/audits/decoupling-2026-09-13/`。
`evidence.json` 固定最终行为源码提交、构建命令、退出状态以及 `runtime_tests_executed: false`。
所有输出均为本环境开发证据，不是发布认证。

[固定提交的静态证据清单](2026-09-13_DECOUPLING_STATIC_EVIDENCE.json)记录完整参数、日志 SHA256、源码摘要和未执行项目。

| 检查 | 结果 / 实际范围 |
| --- | --- |
| `cmake -S . -B build/decouple-integration ... -DOPENOCEAN_BUILD_TESTS=OFF -DOPENOCEAN_WERROR=ON` | 通过，GCC 15 Debug，显式现有 yaml-cpp 前缀，SDK bundle 开启 |
| `cmake --build build/decouple-integration --parallel 4` | 通过；12 模块、Core、CLI、AppHost、RuntimeHost、Builder/Installer/Validator 与 SDK staging |
| 仓外 SDK consumer CMake configure/build | 通过；独立链接 Plugin Package、Process、Runtime，未执行产物；消费者源码保存在证据目录 |
| `python3 scripts/quality_gates/check_modules.py` | 通过；12 modules，0 ownership/dependency violations |
| `python3 -m compileall -q ...` | Service 与测试、模块检查脚本及其测试语法检查通过；未导入执行测试 |
| `npm --prefix studio run build` | tsc 与 Vite 通过，测试 TS 代码参与类型检查；保留大于 500 kB chunk 的构建警告 |
| `clang-format --dry-run --Werror`（修改文件） | 149 个 C++ 文件通过，未扩大到无关源码 |
| `c++ -std=c++20 -fsyntax-only ...` | 8 个修改/新增测试翻译单元通过：Runner、Engine、Artifact shutdown、SDK、SDK writer lock、SDK toolchain、Process pool、Trace；未链接执行测试 |
| `git diff --check` | 通过 |

本轮没有执行完整 clang-tidy/cppcheck、覆盖率或 sanitizer 分析；旧静态分析遗留不因此视为已关闭。
本表对应行为源码 `a547dd0fdac7a9e0c79759324885f03898e2b137`。后续本轮提交只更新文档证据，不改变已检查的执行实现。

新增/修改回归库存：Engine edit-reservation/admission/run identity、PreparedRun 冻结及编译拒绝；Process budget/one-shot/pool key/argv；
Artifact 无分配 shutdown；SDK staging/registry/回滚/文件锁；Trace bounded read；
Service HostChannel/失联/取消确认/状态归属/提交失败；Studio queue/request scope、图编辑冲突、运行观察；模块/工具归属门禁。
C++ 回归翻译单元只编译，Python 只 compileall，TS 测试代码只 tsc；**无测试发现执行、ctest、pytest、Vitest 或浏览器测试执行**。

## 剩余风险与后续验收

1. 高：复合依赖闭包仍逐包发布，完整闭包崩溃原子性、HotReload 内存 generation 回退与部分清理重试日志尚不完整；不能把单文件原子写入说成全事务原子。
2. 高：SDK 系统锁协调安装/卸载写者；独立 SDK 写进程与 Engine 正在运行的插件尚无跨进程共享运行租约。生产操作仍需独占维护窗口。
3. 中：历史运行记录、诊断与每运行事件环保留到 Engine 销毁，没有全局历史淘汰上限；线程和共享资源已分开释放，但不能承诺任意长服务内存恒定。
4. 待验证：低内存/线程创建失败、文件删除失败、Windows Job/继承管道/同步写取消、嵌套故障传播、并发与取消需运行故障注入和平台检查。
5. 待审计：Service 全部 HTTP body、结果文件大小与领域并发组合仍需完整边界覆盖。运行创建/恢复的跨文件状态发布并非数据库事务。
6. 历史未达标：标准 Trace 磁盘开销约 35.6% 高于 5%；覆盖率低于 95% 行/90% 分支/关键链 90%。本轮不重测、不豁免。
7. 用户暂缓的测试和 Windows 8h 均未通过；Linux 1h/8h、Windows 平台与1h、sanitizer、完整 Service/Studio E2E、外部插件和干净双平台产品包仍待固定候选认证。

本轮源文件拆分、状态接口和静态审计记录均已提交；上述运行与生产门禁不因结构改善而自动关闭。
