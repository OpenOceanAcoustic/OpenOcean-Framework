# OpenOcean Framework current context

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
