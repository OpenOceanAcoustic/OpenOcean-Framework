# 后端性能与冗余设计审计

日期：2026-09-15。状态：静态审计完成；未修复；运行验证待执行。
未提交；Verified=false；Production Closed=false。

## 结论和证据边界

当前后端存在明确的重复工作、请求阻塞和随数据规模增长的成本问题，不能仅靠前端优化解决。
尤其是插件全库重复检查、控制通道队头阻塞、上传阻塞事件循环、缓存无界读取、运行历史滞留和项目历史全量恢复。
这些问题支持优先整治控制面、存储和数据所有权，**不支持推倒 Core/Service/Studio/Distribution 或取消进程隔离**。

本轮是全后端范围的候选扫描和关键调用链人工审计，不是每行代码的形式证明或运行性能认证。
扫描 Framework 477 个源码/头文件/描述/构建文件、Domain-Marine 26 个文件；
覆盖 12 个 C++ 模块、AppHost、Service、Python SDK、Distribution、领域 worker 和模型桥接。
未审计独立 Field-Core/Field 模型内部数值算法；未改实现、未重启演示服务。
Framework 基线 HEAD `f30770e8f5904d3e8f7878d38a1db4ef4263826f` 加本地工作区；
领域基线和逐文件 SHA-256 见 [机器证据](../../../../audit/backend-performance-2026-09-15.json)。
该证据同时保存已安装包文件统计和前轮浏览器测量副本。搜索命中不计作缺陷。

本轮仅运行模块静态门禁：`python3 scripts/quality_gates/check_modules.py`，
结果 `12 modules; 0 ownership/dependency violations`。
未运行测试、E2E、压力、求解器或新增性能基准；未重新编译，因为没有实现改动。
下列回归场景是后续验证要求，**不是本轮已编写或已通过的测试**。

前轮本机浏览器两次打开可编辑耗时 4472/3880 ms；模板请求 1677/1647 ms；
创建会话请求 1808/1750 ms。它们是端到端请求耗时，包含排队和处理，不能当作各函数 CPU 耗时相加。
四个插件 inspect 响应合计 2,297,406 bytes。测量时没有运行 Bellhop。
本轮文件 stat 显示安装库有 7 个版本条目、761 个摘要文件、19,400,776 bytes；
这是逻辑读取量，不是物理磁盘读取量，操作系统页缓存可能命中。

优先级：P1 是应优先修复的交互/可用性或资源上界缺口；P2 是确定存在的放大成本，
需要规模测量决定优化投入。不将任何项宣称为已经发生 OOM、死锁或生产事故。

## P1：优先修复

### F01 全量包校验进入编辑热路径，而且同一次目录构建检查两遍

- 位置：`cpp/src/app/engine/prepare_catalog.cpp:41,63,91,139,257`；
  `cpp/src/app/engine/sessions.cpp:141`；`cpp/src/plugin/sdk_inspection.cpp:103`。
- 代码事实：`build_compile_catalog` 遍历所有安装包调用 inspect，随后调用
  `list_templates_locked` 再遍历 inspect。inspect 读取每个摘要文件、计算摘要，并保留文件内容。
  空会话 `create_session` 也调用 `validate_edit → build_compile_catalog`。
- 触发/影响：打开空会话、编辑校验、目录查询随**全库文件总量**增长，而非只随当前图增长。
  按当前目录，一次完整 compile catalog 会在这两轮循环中逻辑读取至少约 38.8 MB 的摘要文件，
  还不含额外 manifest/interface 读取。旧版本与当前图无关的插件也参与。
- 结论：重复全量工作已确认；前轮延迟与该路径一致，准确 CPU/I/O 占比未采样。
- 修复：Plugin Package 产出按精确版本/摘要/安装 generation 标识的不可变索引；
  编辑目录复用已验证描述，编译按实际依赖闭包取描述。安装/替换/卸载原子发布并失效缓存。
  空图只做其必要结构校验；不能绕过非空图、依赖完整性和运行前校验。
  外部修改安装文件的检测策略必须明确，不能以永久信任路径替代摘要校验。
- 待验证：冷/热目录、1/10/100 包、安装替换与损坏文件、相同版本不同摘要、并发读/安装。

### F02 两层串行控制通道使重请求挡住取消、状态与其他会话

- 位置：`service/openocean_service/adapters/interactive_app_host.py:53`；
  `cpp/tools/openocean_app_host/run_interactive.cpp:11,96,121`。
- 代码事实：Service 持锁覆盖启动、JSON 编码、发送、等待响应及解码；AppHost 收一条、执行一条、输出一条。
  多个 HTTP 工作线程不能使该通道并行。取消/观察与模板/项目操作使用同一通道。
  计时起点在取得锁之后，现有 command duration 日志不包含 Service 等锁耗时。
- 影响：慢目录查询/项目恢复造成跨会话队头阻塞；请求锁等待没有独立 admission/deadline。
  当前 HTTP 延迟不能仅用 AppHost duration 日志解释。实际最大取消延迟未测量。
- 修复：先去掉 F01 重复工作；增加排队/执行/传输分段耗时、有限入队和端到端 deadline。
  然后把只读不可变目录查询与控制指令分离，设计请求 ID 多路响应/有界调度。
  同一会话写事务保序，取消/状态有可用通道。不能只删除 Python 锁，C++ 仍然串行且响应会错配。
  不能自动重放有副作用命令。
- 待验证：慢查询期间其他会话状态/取消响应、过期入队、进程 generation、响应乱序及故障恢复。

### F03 上传处理阻塞 FastAPI 事件循环，大小检查发生在全量读取之后

- 位置：`service/openocean_service/routers/plugins.py:100,116,119,121`；
  `services/engine/plugins.py:63`；`services/request_boundary.py:7`。
- 代码事实：async 上传处理器执行 `await item.read()` 全量读入后才检查 128 MiB；
  随后直接同步写文件、复制包并调用阻塞 AppHost 安装。没有 await/to-thread 转交安装。
  JSON body 的 16 MiB 边界不等于 multipart 上传总预算。
- 影响：安装期间该 Service 事件循环不能正常处理其他协程；过大文件在拒绝前已经物化，
  多文件也没有本处理器的聚合预算。上游 ASGI/multipart 版本限制需单独核实，不能代替应用预算。
- 修复：有界分块复制、单文件/总字节/数量预算；安装和文件工作转交有界后台执行器，
  保留现有 Engine 维护准入和失败清理。不能通过添加多个 Uvicorn worker 直接解决共享宿主状态。
- 待验证：慢安装时健康/取消接口可达、超大单文件、聚合超限、断连、安装失败与暂存清理。

### F04 缓存读取根据文件大小直接分配，没有前置条目读取预算

- 位置：`cpp/src/cache/cache_store.cpp:204,216,226`；`cpp/include/openocean/cache/cache_policy.hpp:15`。
- 代码事实：读文件大小后只检查最小 44 bytes，随后 `vector<uint8_t>(file_size)`，再校验 magic/checksum。
  `CachePolicy.max_bytes` 用于写容量管理，没有在这个分配前限制读取。
- 影响：异常/被替换/巨大缓存文件可在判定损坏前产生巨量内存请求；正常大条目也叠加复制峰值。
  当前没有运行恶意文件/OOM 演示。
- 修复：有限单条目大小、头部长度验证后分配、分块摘要/读取，无法物化的结果使用 Artifact；
  `exists` 目前也完整读并校验，调用者需明确它是完整验证而非廉价 stat。
- 待验证：稀疏大文件、伪造长度、截断、超限，错误保留诊断且不影响其他运行。

### F05 活动运行有上限，历史运行及其关联对象没有全局上限

- 位置：`cpp/src/app/engine/execution.cpp:624,729`；`run_types.hpp:37`；
  `run_observation.cpp:15,25,41`；`service/openocean_service/state/memory_store.py:211`。
- 代码事实：成功登记的运行长期留在 `runs`；正常结束会 shutdown 进程/共享区，但不删除历史记录，
  仍保留事件、诊断、控制器、资源容器及 prepared project 的 shared_ptr。
  `reap_completed_workers` 每次开始新运行扫描全部历史，只 join 线程，不淘汰记录。
  Service 列表读入全部运行文件后才按 lifecycle 过滤，无分页。
- 影响：历史内存、状态文件及查询/准入扫描成本随总运行数增长。
  **这是保留策略和所有权缺口，不等于已证明 worker/共享内存泄漏**。
  prepared project 引用是否延长关闭项目内存寿命需要专门生命周期验证。
- 修复：分离活动运行所有权与可持久化历史摘要；终态清理成功后释放重对象；
  有界历史缓存、索引分页、显式保留/归档策略；当前暂停 checkpoint 及失败资源不得误删。
- 待验证：大量短运行后 RSS/线程/句柄/历史计数、关闭项目后引用释放、保留历史报告可读。

### F06 项目事务复制整个项目，checkpoint 没有缩短历史重放

- 位置：`cpp/src/project/project_workspace.cpp:24,280,332,380,502,706`。
- 代码事实：资产状态按值保存完整 BlueprintAsset；每次 apply 执行 `auto candidate = impl_->assets`。
  journal 保存受影响资产的完整 before/after，prepared/committed 分别编码并原子写。
  open 加载全部资产、扫描并解析所有 journal，从序号 1 校验重放并把全部记录留在内存。
  checkpoint 重写所有活跃资产，写序号/摘要描述；open 没有从该 checkpoint 跳过旧日志的路径。
- 影响：改一个节点成本受整个项目大小影响；编辑越久重新打开越慢，磁盘和 undo 内存继续增长。
  这不能通过“定期调用当前 checkpoint”消除。
- 修复：不可变资产快照或仅复制 touched assets；journal 增量记录配必要恢复快照；
  checkpoint 定义可验证的恢复起点与 undo/审计归档边界，索引历史并按需加载。
  历史不能直接删除，崩溃恢复/哈希链/撤销语义必须先设计迁移。
- 待验证：单资产与千资产同样编辑的成本、万次事务后的恢复、checkpoint 前后撤销及崩溃窗口。

## P2：已确认成本，规模与收益待测量

### F07 缓存写入每次全目录扫描排序；默认无限额仍执行扫描

- 位置：`cpp/src/cache/cache_store.cpp:109,118,127,153,164,310`；
  `cpp/src/api/runner.cpp:535`；`cpp/include/openocean/cache/cache_policy.hpp:15`。
- 每次 put 调用 capacity policy，哪怕 max_entries/max_bytes 都为 0，仍扫描并排序 N 个文件：
  单次约 O(N log N) 元数据工作。批量淘汰每删除一个又扫描排序。
  整个 put、get、摘要和 fsync 在**该 FileCacheStore 实例**锁内；Runner 每运行新建实例，
  不能误称所有运行被同一 cache mutex 串行化，跨实例同目录预算协调反而不足。
- Runner 使用默认无 TTL、无总字节/条目限额策略；长期产品缓存没有接入 Engine 全局容量策略。
- 修复：缓存索引/增量记账/一次选定淘汰集；明确跨实例协调和有限产品配置。
  无限制策略可跳过不必要扫描，但不能以默认无限缓存作为长期解决方案。
- 待验证：不同缓存基数写耗时、批量淘汰、四运行同目录、一致性与磁盘空间故障。

### F08 状态 GET 轮询写磁盘，且存储全局锁覆盖 fsync

- 位置：`service/openocean_service/services/engine/runs.py:215,250`；
  `state/memory_store.py:170,221,266`。
- 非终态每次读取 run_status 都保存整个 RunRecord，即使状态没变；持 store 全局锁完成验证复制、
  JSON 编码、写入、fsync、replace。其他会话/运行文件访问共用此锁。终态有短路，不能称终态也总写。
- 修复：按 host state revision/实际变化落盘，观察读用不可变内存快照；
  必须持久的接受/终态转换继续可靠提交；文件 I/O 通过明确写序号移出全局登记锁。
- 待验证：不变状态轮询不产生写入、终态不丢、并发读写与失败恢复。

### F09 结构化重构仍有多重深复制和重复文档事实

- 位置：`services/engine/host_documents.py:18,34,117,123`；
  `state/memory_store.py:47,268`；`models/structured.py:44`。
- `object_copy` 是递归验证并复制，不是廉价类型转换。请求/响应在多个门面反复调用；
  session 同时保存完整 document 及其 graph 副本，to_json 复制，_write_json 再复制。
  结构化值没有重新变成字符串，但 O(文档大小) 遍历与物化发生多次。
- 修复：入口验证一次；区分已验证只读文档与边界 DTO，明确 ownership transfer/snapshot；
  document 为事实源，graph 作为兼容投影。不能简单返回可变 dict 共用，破坏会话隔离。
- 待验证：对象复制次数/峰值内存、合法新旧 DTO 一致性、跨会话可变对象隔离。

### F10 编辑元数据返回过重，Service 与 native 重复解释安装结构

- 位置：`service/openocean_service/services/engine/plugins.py:88,112,154`；
  `cpp/src/app/engine/prepare_catalog.cpp:41`。
- inspect 每次读取 registry/package/manifest/interfaces/editor JSON/editor YAML/sample 并返回；
  不是只取当前节点卡片所需字段。native 模板目录与 Service inspection 各自解释包元数据。
  前轮四包响应 2.3 MB；首次 metadata 已并行请求，不能再以“改成 Promise.all”当修复。
- 修复：Package 所有者生成并版本化 editor index；Service 投影读取同一描述源；
  轻摘要、指定节点描述、完整开发检查分开；ETag/摘要缓存保持精确身份和失效。
- 待验证：首屏字节量、同版本替换、未知契约和版本并存、字段完整性。

### F11 Trace 分页一页完整读取/解码两遍，再线性扫描

- 位置：`cpp/src/app/engine/observation.cpp:63,84,94,98`；
  `cpp/src/trace/trace_storage.cpp:40`；`cpp/src/trace/trace_query.cpp:17`。
- trace_events 先 trace_summary 完整读并验摘要，再读同一文件构造 artifact；query 又检查全部序号，
  再从头过滤到 after_sequence。分页不是按页 I/O；总成本随文件大小而非 page size 增长。
- 修复：一次读取验证所得 artifact 复用；已完成不可变 Trace 的有界缓存、序号偏移索引或分块存储。
  保留完整性验证，不通过跳过摘要换速度。
- 待验证：第一页/末页读字节和解码次数、损坏检测、缓存失效。
  历史 Trace 开销未达要求的记录仍有效为历史风险，不能用于推断本候选具体开销。

### F12 数据直连实际复制 payload，内联数据没有运行总内存账本

- 位置：`cpp/include/openocean/runtime/run_context.hpp:104,314`；
  `cpp/src/runtime/run_context.cpp:286,305`；`runtime_input_binding.cpp:100`；
  Domain `python/openocean_marine/worker.py:198,215`。
- DataPayload 是 vector<byte>；get_data 锁内返回拷贝，direct connection 把副本存入下游。
  多消费者扇出会保留多份数据；checkpoint_data 拷贝整个 data_store。
  普通 put/publish 的内联 vector 不经过 512 MiB SharedArtifactBudgetLedger，
  所以共享区预算不代表整个宿主内存预算。Domain 当前结果强制 JSON 内联，编码后检查输出字节数。
- 修复：不可变共享 payload 引用、消费生命周期/最后使用释放、内联累计预算；大数组 Artifact，
  下游显式只读视图及有限解码。不得原地共享可变缓冲区或放宽 JSON 上限掩盖问题。
- 待验证：多路扇出大对象 RSS、失败输出不可见、帧隔离、checkpoint 内存、Artifact 完整性。

### F13 Shared Artifact 全量摘要计算持有 store 锁

- 位置：`cpp/src/artifact/shared_artifact_store.cpp:675,702,729,748`。
- open_read_only 与 commit 的 map/hash 覆盖整个 buffer，且在 store mutex 内；每次读都验摘要。
  当前 store 属于运行，主要阻塞同运行的其他 Artifact 操作，不是全 Engine 一个 store mutex。
- 修复：锁内取得拥有生命周期的 lease/mapping 预留，锁外计算，再校验 generation/lease 并提交。
  除非能保证发布后物理不可变，否则不能删掉重复读校验。
- 待验证：大共享区并发读/释放/取消、generation 变化、外部修改的检测。

### F14 编译器集合算法及线性图查询有明显规模放大

- 位置：`cpp/src/compiler/graph_compiler.cpp:223,227,310,1223`；
  `cpp/src/blueprint/graph.cpp:571`。
- 支配集合给每个可达节点初始放全部可达节点，空间 O(V²) 个集合元素；固定点循环反复复制、
  相交树集合。计划构造逐节点调用线性 find_node，存在 O(V²) 查询工作。
  编译 API 没有对应的统一节点/边/分析内存预算；JSON 字节限制不能保证分析成本有合理上界。
- 修复：编译期节点/端口索引、紧凑 bitset/工作列表，必要时成熟支配算法；
  建立可诊断的编译资源预算和取消检查。数据/控制/调用图语义不能合并或删减。
- 待验证：线性链、宽 DAG、分支/循环、不同存储顺序，分析峰值与语义对照。

### F15 CPU/I/O 已分工，但共用一个优先队列并反复移出不匹配任务

- 位置：`cpp/src/concurrency/thread_pool.cpp:89,575`；
  `cpp/src/runtime/dag_executor.cpp:690`；`cpp/src/app/engine/resources.cpp:27`。
- pop_global_task_locked 为取指定 kind，从统一 priority_queue 逐个 pop 不匹配任务，随后重新 push，
  且在 global_mutex 内；极端混合队列一次可做 O(Q log Q) 操作。
  默认最多 8 CPU worker 时只有 2 I/O worker，生产 Python/协议任务使用 I/O 路径；
  因此允许 4 个 run 和最多 8 个 worker 不意味着默认可同时执行 4 个进程节点。
- 修复：CPU/I/O 分队列保留优先级，显式产品 I/O 配置并核算 worker 等待者；
  再决定事件驱动 I/O 是否值得。不能无限加线程，也不能把所有 Runtime 模式强行并行。
- 待验证：混合任务公平性、4 run 实际进程重叠、队列拒绝/取消、CPU 任务不受进程等待耗尽。

### F16 嵌套定义编译可复用，但每个调用帧仍复制/改写整份局部计划

- 位置：`cpp/src/runtime/blueprint_language_runtime.cpp:865,874,880,230`；
  `cpp/src/compiler/blueprint_program_compiler.cpp:81,111,207`。
- 编译器 loaded/complete 已避免重复解析闭包，不存在“每次都无限展开”的问题。
  Runtime 每帧复制 nodes/edges/order/control，再把所有 ID 改写为 frame ID；
  特定公共输出回退查询调用 checkpoint_data，只找一个输出也会复制全部数据。
- 影响：循环中频繁调用较大复合图时，成本随调用次数 × 定义规模增长。
- 修复：共享不可变 CompiledCallable，Frame 仅保存 PC、值槽、实例地址和 continuation；
  定点输出查询替换全量 checkpoint 拷贝。保持显式栈、失败提交和状态隔离。
- 待验证：重复调用小/大子图、菱形依赖、不同实例状态、失败/取消及恢复身份。

## 冗余设计判断与尚待确认的风险

已确认的设计冗余主要是：编辑目录与完整包验证混用（F01）、Service 双文档及多重深复制（F09）、
目录元数据多处解释（F10）、Trace 查询双解码（F11）、帧复制定义与实例寻址混在一起（F16）。

以下保留为取舍/待验证，不额外计作确定缺陷：

1. Engine 组件共享 gate，部分彼此直接读注册表。文件拆分改善了职责，但协调仍集中。
   已看到安装/运行清理/join 移出登记锁的路径，不能写成“所有 I/O 都在全局锁里”。
   需采集锁等待后按状态所有者细化，先定义跨组件事务顺序。
2. Python 当前走 OneShotProcess；Engine 的池策略 max_requests_per_worker=1，运行结束 shutdown 池。
   有池模块不等于享受跨节点/跨运行预热。对小配置节点启动可能占主要成本，但没测出占比。
   这是保守隔离策略；只有支持 reset/health/generation 的插件才能显式启用复用，不能当作删除隔离的理由。
3. SDK 包归档/安装反复 inspect，完整性边界中的重复检查有合理性；
   应传递已验证闭包及只读所有权避免同事务重复读取，但不能只凭调用次数删校验。
   跨契约目录与包安装的崩溃原子性仍是已知未关闭风险。
4. `install_uploaded_apkg` 复制到 `staged-*.apkg`，上传 finally 仅清理 upload_root；
   staged 文件保留没有当前自动淘汰路径。需定义安装审计保留还是临时文件，防止磁盘积累。
5. Graph Scheduler 失败传播仍递归，极长合法链可能压迫 C++ 栈；
   改为迭代工作列表前应核验图最大规模及取消语义，当前未运行栈压力场景。
6. 通用 codec 的结构/数字/重复键检查是必要边界成本；不能为了速度退回手写宽松解析。
   Field-Core 的 JSON 文本只在最后外部桥接边界编码属于兼容，不算内部字符串滥用。
7. Distribution 没有另造服务端调度器的代码证据；其打包和构建开销不应混入在线请求性能。
8. 现有一条 Runner 入口下的 DAG、Hybrid、Simulation 是不同执行语义。
   存在复用优化空间，但不能直接视为三个多余引擎删除。

模块门禁证明清单层没有归属/依赖违规，不证明上述协调锁、数据复制和运行时复杂度已解耦。
本轮对 Foundation/Identity/Contracts 的通用入口以及 SDK/Distribution 做范围扫描与边界抽查；
没有发现足够代码证据再列独立 P1，不代表不存在性能问题。

## 修复责任与建议顺序

| 批次 | 责任范围 | 对应问题 | 必須保持的边界 |
|---|---|---|---|
| A | Package/Application/Service | F01、F02、F03、F10 | 精确身份、安装失效、取消可达、不重放 |
| B | Storage/Application/Project | F04、F05、F06、F07、F08 | 有限预算、终态持久性、恢复/undo 历史 |
| C | Service/Runtime/Artifact/Observability | F09、F11、F12、F13、F16 | 不可变所有权、结果提交、摘要完整性 |
| D | Compiler/Foundation/Application | F14、F15 | 三图语义、确定性、有限调度 |

不是要求按编号完全串行实施；接口和证据由集成协调，各模块可按实际依赖推进。
A 先消除已观测首屏重复工作，不等待复杂调度器重构；B 同时处理长期资源规模。
暂不引入新的微服务、通用中间件总线或第二套调度框架。

允许恢复测试后，用同一锁定提交记录：冷/热打开、插件数、资产数、历史事务数、缓存数、
Trace 文件大小、payload 大小和 run 并发维度；输出 p50/p95/p99、CPU、RSS、逻辑/物理 I/O、
锁等待、目录扫描次数、JSON 字节和持久化次数。当前不承诺具体提速倍数。

本轮交付仅为审计报告和证据；运行稳定性、Windows 行为、算法吞吐及覆盖率认证仍未完成。
