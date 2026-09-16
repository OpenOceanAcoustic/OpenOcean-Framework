历史状态快照；不代表当前代码验证状态。

# OpenOcean Framework current context

## 最新任务：后端性能修复仍在 Implementing

2026-09-15 基线 `f30770e8`；F01–F16 已开始落地，但**尚未全部完成**。
见 [逐项实施与风险](docs/framework/当前/后M20开发日志/2026-09-15_BACKEND_PERFORMANCE_IMPLEMENTATION.md)
及 [修复账本](audit/backend-performance-remediation.json)。测试、E2E、压力与性能测量均未运行。
下文结构化接口轮次的历史完成结论不代表本轮性能工作完成。


## 当前结论与边界

产品 `0.0.2-alpha.1`，当前分支 `feat/structured-interfaces`，本轮基线 `9ee152c`。
本轮完成全局字符串接口审计与结构化改造，范围包括 Framework 和兄弟 Domain-Marine。
**结论仅限实现、编译与静态审计；工作包 Implementing；Verified=false，Production Closed=false。**
测试、E2E、基准及压力验收按用户要求暂缓／未运行。完整证据见
[结构化集成索引](docs/framework/当前/后M20开发日志/2026-09-14_STRUCTURED_INTEGRATION.md)、
[兼容迁移说明](docs/framework/当前/后M20开发日志/2026-09-14_STRUCTURED_COMPATIBILITY.md)和
[逐项审计账本](audit/structured-interfaces.json)。
上一轮领域实现和历史证据保存在
[改造前快照](docs/framework/当前/后M20开发日志/2026-09-14_PRE_STRUCTURED_CONTEXT.md)，不能认证当前代码。

OpenOcean 保持通用 Blueprint-style simulation framework。公共领域类型归独立
`OpenOcean-Framework-Domain-Marine`，Field-Core 通过 worker 内显式桥接消费它们。
Framework 主进程和公共领域类型均不链接 Field-Core 或模型实现。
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
| Package | 保留旧 v2；新 spec v3 按语义声明 domain_contracts.v1 / structured_values.v1，python_worker kind；非执行契约 catalog | 精确描述闭包及类型/格式检查；跨 catalog 与插件安装的崩溃原子性不作保证 |
| Worker | 普通 v3、simulation v4 | Linux 编译；故障和 Windows 回归未运行 |
| Identity / checkpoint | semantic_identity.v3；Hybrid v5、Language v2、Simulation v3 | 旧 checkpoint 拒绝恢复；旧 Snapshot 只读；回归未运行 |
| Shared Artifact | shared.v2，Linux shm_open/mmap、Windows mapping | 清理所有权修复；物理预算和平台运行验证未执行 |
| 运行资源 | 上限 4 runs、8 workers、512 MiB；完成后释放运行资源并保留历史 | 编译与静态审计；真实重叠、取消隔离与资源归零待运行 |
| Domain SDK | contract-package.v1；ContractTraits、DomainContractRegistry、SemVer requirement resolver；Python openocean_sdk | 版本范围只在准备时解析为精确锁；新包不改旧锁 |
| 展示 | openocean.scalar-grid.v1，Snapshot 持久化摘要 URI、Service 有界读取、Studio 通用网格 | 8 MiB/65536 cells；动态与浏览器回归未运行 |

Process 隔离承诺故障隔离及受管资源回收，不承诺抵御主动逃逸的恶意代码。
失败清理保持归属；Engine 发现无法完成资源清理时拒绝新运行，不能伪装成功。

## 结构化工作包与状态所有权

| 工作包 | 实现 / 接口 | 后续验证 |
|---|---|---|
| Foundation / Contracts | 有界 JSON/YAML、对象 codec、嵌套 ParameterSet、FieldPath、Identifier、SemVer | 转义/重复键/数字预算、生命周期与跨语言用例 |
| Identity / Runtime / Compiler | typed keys、准备路径、显式资产/节点来源、v3 身份、新 checkpoint | 分隔符/Unicode、嵌套状态、恢复/取消与数值模型对照 |
| Process / Plugin Execution | worker 对象请求、结构化工厂与缓存键、Command variant 参数 | 真实进程故障、资源和并发隔离 |
| SDK / Package / Marine | 对象声明和包描述、有限读入、显式模型 Request/Options/ResourceGrant | 三包安装与模型闭环、跨语言语义一致性 |
| AppHost / Service / Studio | typed request、对象文档及版本适配、字段路径、handle/选择映射、校验编辑状态 | REST/浏览器、过期响应与并行编辑 |
| 集成 | 模块、SDK 导出、审计清单/门禁、编译/类型/格式记录 | 恢复运行测试后再讨论 Verified |

计算转换使用类型化函数，生命周期对象独占状态；JSON 文本只保留在协议/文件/旧 DTO 边界。
SDK Python 的 `semantic_digest` 使用统一语义字节文法和显式 SHA-256；不是 native XXH64 四通道缓存摘要。
普通字符串不会被当成嵌套 JSON；旧接口的静默零值/默认坐标不再兼容。
C++ 需重编译；领域 worker 和 native 同步打包；不更改公共领域描述或独立模型源码。

## 领域增量与依赖链

描述唯一来源 → 生成 C++/Python 类型、codec、traits/表单 → typed Node 接口 → APKG →
后端完整对象候选分析与 revision 事务 → 不可变依赖锁 → Runner/受管 Python worker →
领域校验与模型桥接 → 公共结果/显式网格投影 → Snapshot/Service/Studio。

`marine-base → marine-environment → acoustic-field` 表示消费顺序；新信号包可以依赖已有包，
不能让旧包反向依赖新包。每个包独立版本、描述摘要与 CMake target，Python 聚合 wheel 提供安装便利。
继承、显示名和字段相似不授予兼容身份；公共视图是显式投影后的真实 Base 输出。
自动连线只处理数据；输入占用、歧义、循环、revision 冲突不能靠猜测修复。

| 本轮工作包 | 已实现 / 所有权 | 下一步 |
| --- | --- | --- |
| G0 | 描述、端口、闭包与版本身份；冻结文档 | 兼容变化走 ADR |
| W1 | Framework SDK 生成器、C++/Python 绑定、registry/catalog、精确锁与结构校验 | 执行跨语言/安装/缓存回归 |
| W2 | 独立领域库三个公共包、物理校验、示例与类型 | 执行一致性、单位/形状及增量兼容回归 |
| W3 | Application 自动连接；Service/Studio 参数与端口、通用网格展示 | 真后端浏览器流程 |
| W4 | 配置/导入、Field-Core 桥接、Bellhop2D/RAM 受管插件 | 两模型真实闭环、取消/失败与数值验证 |
| W5 | 三个包构建、SDK 消费编译、蓝图生成、文档与静态审计 | 按用户后续安排恢复运行验收 |

所有包仍为 Implementing；组件源码合入不等于工作流状态 Integrated 或 Verified。
本轮未关闭前一轮 Engine/Process/Artifact/Service/Studio 的运行验证缺口。

## 前轮基础设施工作包与交接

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
- 前轮历史参考依赖锁：插件 `bd6204e7e63bd6d70c0e980690173910d80d2d4d`，Field-RayMode 模型 `4d3cfdf225805579f554716c911b67f72c4b8f17`。本轮没有重新运行插件数值/执行认证。

[重构前历史证据快照](docs/framework/当前/后M20开发日志/2026-09-13_PRE_DECOUPLING_CONTEXT.md)保留原测试、覆盖率、性能与网络记录，均注明历史性质。

领域模型精确源码锁见领域仓库 `models.lock.json`：Core 51f7f44、RayMode 4d3cfdf、PE e42cea0。
本轮仅编译模型与 CPython 扩展、构建包，未执行求解器。首批桥接为二维单源单频子集；
Python NumericField 只物化授权 float64_le 文件 Artifact，结果有界内联。
三维/时间公共类型不意味着这两个模型接受全部表示。大结果 Artifact 发布、共享内存物化及跨平台产品认证仍需扩展/验证。


## 本轮核验锚点

最后产品行为提交 `6620ebc`，Domain-Marine 行为提交 `8fe2a41`；此后的集成提交仅补充账本、静态门禁及文档。
2026-09-14 核验：Framework 549 个、Domain 22 个非测试源码文件，651 条当前候选全部登记；
212 个本轮改动 C++ 文件格式合格，12 个模块无边界违规。源码扫描不代表语义形式证明。
Linux AppHost/Builder/Installer/SDK、Studio 类型和生产构建、Python 语法、OpenAPI 锁定检查通过。
仓外 SDK 和 Marine 原生模块编译、三个 APKG 构建完成；没有执行回归、模型计算或浏览器流程。
可追溯产物：`build/structured-evidence/index.json` 和兄弟领域仓 `build/structured-*.log`。

## 最近本地演示（用户追加要求）

前端已在 50002 启动，后端仅在本机 8765；两者通过本地代理连接。C++ clean-first 和 Studio 重编译完成。
真实浏览器演示打开 MarineDemo（9 节点、12 连线），访问节点库和模型属性；演示会话写句柄已释放，项目持久化保留。
修复 Interactive probe 解包后插件列表误报 ok=false；新增回归只做语法检查。
这次用户授权的界面演示已运行，不等于完整 E2E、模型计算或生产认证。详细入口和证据见
[本地演示记录](docs/framework/当前/后M20开发日志/2026-09-14_LOCAL_DEMO_50002.md)。

## 参数编辑便利性修复（2026-09-15）

Studio 从插件精确契约闭包解释嵌套参数；对象使用分组表单、数组使用增删列表，结构化草稿显式应用。
补齐 socket path/default_data；缺少描述的旧 json 字段保留明确的高级入口。Framework 不写死领域字段。
前端编译、静态门禁与只读界面演示完成，新增回归未运行；专用剖面/导入控件和领域标签仍未完成。
参见[参数表单记录](docs/framework/当前/后M20开发日志/2026-09-15_PARAMETER_FORMS.md)。

## 可连线 Munk 工作流（2026-09-15）

完整对象端口改为局部定位，卡片默认紧凑；参数/契约折叠不隐藏连线点。
新增 profiles APKG 配合 sources/Bellhop2D，MunkBellhop2D 项目为 12 节点、15 连线，真实 Runner 及 Studio 运行完成。
同步修复 Engine Python 固定参数漏传、Studio 事件游标跳条。输出为 40×99 TL 网格，有效掩码保留。
自动回归仍未运行，不做数值收敛/生产认证；原 MarineDemo 保持不变。
详见[工作流记录](docs/framework/当前/后M20开发日志/2026-09-15_MUNK_WORKFLOW.md)。

- Munk 230 Hz 示例已改为 301×501（深度×距离），−80°..80°、50 km；展示/Snapshot 上限同步至 262,144 点。真实 UI 运行 ui-manual-1789449923770 completed 12/12；证据见后 M20 日志 2026-09-15_MUNK_WORKFLOW。大数组 Artifact 与同 schema 多版本选择缺口仍保留，自动回归未运行。

- 当前 50002 演示的 Studio 启动默认项由本地 `studio/.env.local` 的 `VITE_OPENOCEAN_STARTUP_PROJECT`、`VITE_OPENOCEAN_STARTUP_PROJECT_ID`、`VITE_OPENOCEAN_STARTUP_ASSET` 配置，自动打开 Munk 230 Hz / 50 km / 301×501。未配置时保留手动工作台。已验证新浏览器进入及刷新均加载 12 节点、15 连线，无自动运行；复用已打开项目，避免刷新遇到重复写锁。证据：`build/demo-50002/munk-230hz/default-workbench.json`；Studio build/typecheck 和静态门禁通过，自动测试套件仍暂缓。

- 已还原卡片视觉样式，并为默认 Munk 蓝图配置常用物理量直编。通用数值/等距轴控件绑定声明参数，海洋预设在 Domain plugins/munk-card-controls.json；浏览器参数往返保持原 230 Hz / 50 km / 301×501，完整字段保留在高级设置。见 Munk 日志；自动回归未运行。


## 后端性能与冗余审计（2026-09-15）

本轮仅做范围扫描、关键调用链审计和模块静态门禁，没有修改后端实现或运行测试。
发现 16 项有代码证据的问题/成本：6 项 P1、10 项 P2；主要涉及插件全库重复校验、
控制通道串行排队、上传阻塞事件循环、缓存读取预算、历史保留、项目复制/全量重放、
轮询 fsync、对象复制、Trace 双读取、payload/共享区锁和编译/调度/调用帧开销。
P1 表示修复优先级，不表示已复现生产事故；算法吞吐与各项实际耗时仍需测量。
12 个模块清单无归属/依赖违规，不证明动态解耦或性能达标。未修复、未提交、未认证。
见[完整审计](docs/framework/当前/后M20开发日志/2026-09-15_BACKEND_PERFORMANCE_AUDIT.md)及
[逐文件快照与已有测量](audit/backend-performance-2026-09-15.json)。

## 通用蓝图基础设施继续修复（2026-09-16）

当前以通用蓝图为重点，Domain-Marine 增量暂停；不变更模型参数和演示网格。
已继续修复控制/状态观察、上传解析前限额、首次历史发布、debug 身份保护、项目 checkpoint 回退、
取消提交、父子控制与异步任务退出、缓存锁和编译预算、资源目录生命周期。
执行了选定的 44 个 C++、35 个 Service 小范围回归；没有运行全量测试、模型、E2E 或压力验收。
工作树未提交，编译与日志证据不能仅用 HEAD 认证。现有演示服务未重启部署。
F01–F16 仍未全部关闭，尤其文件 Artifact 的外层提交所有权、嵌套计划复制及持久化索引需要继续。
详见[通用稳定性修复记录](docs/framework/当前/后M20开发日志/2026-09-16_GENERIC_BLUEPRINT_STABILITY.md)
和 `audit/backend-performance-remediation.json`。状态 Implementing，不标记 Verified / Production Closed。

## 架构审计更新（2026-09-16）

当前四层/12 模块划分可保留，但仍存在严重生命周期边界缺陷。
新增隔离反例确认：AppHost 响应编码异常越过调度线程边界触发 terminate；Service 观察故障将 reconciling
变为 terminal failed、释放会话绑定并停止后续查询。另确认文件产物提前 release、引擎持久化故障恢复缺口、
共用响应通道背压及嵌套/历史规模成本。此次为审计，未修改产品实现，不把上次聚焦回归当作新反例已修复。
参见[架构审计](docs/framework/当前/后M20开发日志/2026-09-16_ARCHITECTURE_REVIEW.md)
及 `audit/architecture-review-2026-09-16.json`。未运行全量/压力测试，未改 Domain-Marine。

## SA 修复实施中的增量状态

通用蓝图 SA01—SA08 仍为 Implementing。异常隔离、状态分离、持久请求声明和独立控制通道已有集成及聚焦验证；
产物事务、作用域故障恢复、不可变编译闭包和历史索引尚未完成。详见
[当前实施记录](docs/framework/当前/后M20开发日志/2026-09-16_SA_IMPLEMENTATION.md)。
Domain-Marine 暂缓；此次未进行全量、模型、E2E、压力或生产认证。

### SA 修复增量：通道与存储恢复

W4 运行/存储故障隔离、日志原提交恢复和故障 API 已集成；W7 目录诊断/刷新已集成。
Service 普通管道写入有期限，超时退出 writer 并保留未知请求相关性，不为解除背压杀掉仍可控制的宿主。
本次集成 Service 43 个相关回归通过，原生/SDK bundle 和模块/结构化门禁通过。
W3 文件事务、W8 索引尚未完成；W6 编译缓存已集成并通过独立聚焦回归，Runtime 轻量帧尚未完成。
实际状态仍为 Implementing，详情见 `2026-09-16_SA_IMPLEMENTATION.md`。

### 基础设施补全：GA01/GA02 已修复

调用深度 64 与地址段预算 256 已分离；暂停恢复夹具补齐身份并保留缺失身份拒绝测试。
当前 9 个聚焦用例（321 个断言）通过；W1 其他异常路径及 W2—W7 仍未完成。
详见 `docs/framework/当前/后M20开发日志/2026-09-16_INFRASTRUCTURE_COMPLETION.md`。
历史审计的两个失败保留为原始证据，不代表修复后仍失败。

### 最新补充：命令原始结果证据（2026-09-16）

W4 部分实现：回执保存有界原响应，支持 `command_receipt_result` 普通通道只读查询；
大响应独立持久文件，验证身份、大小、摘要，旧无结果回执明确拒绝查询。
实现 7f1abb8 / 回归 c88c05d 已集成。AppHost 构建、7 个聚焦回归、模块与结构化门禁通过。
详细证据：`docs/framework/当前/后M20开发日志/2026-09-16_INFRASTRUCTURE_COMPLETION.md`。
W1—W7 整体仍 Implementing，尤其文件根提交事务、持久准入恢复、存储独立控制未关闭。
