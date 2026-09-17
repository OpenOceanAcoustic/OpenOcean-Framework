# OpenOcean 与 Cordis 插件系统对照审计

日期：2026-09-18

OpenOcean 基线提交：`cff109e189925e48f4debe45a65d342afd6029f7`

论文基线：Yifan Shi 等，*A Programming Paradigm for Spatiotemporal Composability*，arXiv:2608.25512 v1，2026-08-26。

## 结论

两者都追求声明式组合、显式依赖、受控生命周期和通用核心，但不是同一类插件系统。

- Cordis 把插件建模成长期运行应用中的动态 component/fiber，核心问题是运行中装载、卸载、依赖出现或消失，以及副作用撤销。
- OpenOcean 把插件建模成可分发的 `.apkg`、类型化计算节点或 Composite Blueprint，并通过 GraphCompiler、ExecutionPlan、Runner 和进程 worker 执行。核心问题是类型安全、确定性工作流、精确依赖锁、隔离执行、缓存与可追溯性。

所以 Cordis 不能替代 OpenOcean 的图编译和科学计算运行时；OpenOcean 当前也没有实现 Cordis 的完整动态组件语义。

## 论文系统的事实边界

论文提出两个核心概念：

- 时间可组合性：组件卸载时，有序撤销其资源分配、事件注册和状态修改。
- 空间可组合性：组件声明依赖，依赖提供者出现、消失或改变时，运行时自动激活或停用相关组件。

Cordis 通过 `ctx.effect` 记录 effect 的 inverse，并按 LIFO 组合清理；通过 reactive coeffect 和 fiber 状态机管理依赖变化。Component Loader 另行提供持久配置树、配置协调和事务式 HMR。见[论文摘要](https://arxiv.org/abs/2608.25512)、[论文 §5.1–§5.2，PDF pp.57–69](https://arxiv.org/pdf/2608.25512#page=57)。

这些保证有明确限制：

- runtime 不验证插件作者提供的 inverse 是否正确，也不验证 coeffect 的交换性。
- 已发送网络数据、被外部观察的文件写入等 system boundary 外的 emission 不能精确撤销，只能延迟提交或做业务补偿。
- Cordis 的依赖核心按 key 名义链接；当前用宿主包管理器的 peer dependency 补版本约束。论文明确把统一的版本化、结构兼容依赖模型列为开放问题。
- context capability 约束只覆盖经代理访问的能力；恶意代码隔离需要外部 sandbox。
- 论文没有 P50/P95、内存开销或受控性能对比。Koishi 的 4000+ 插件是采用度证据；论文同时说明 Koishi 当前使用 Cordis v3，而论文描述的是 v4。

依据见[论文 §5.1.1，PDF p.58](https://arxiv.org/pdf/2608.25512#page=58)、[§5.3，PDF pp.68–69](https://arxiv.org/pdf/2608.25512#page=68)、[§6.1/§6.3/§6.6，PDF pp.69–75](https://arxiv.org/pdf/2608.25512#page=69)。

## 相同之处

| 方向 | Cordis | OpenOcean | 相同程度 |
|---|---|---|---|
| 通用核心 | 元框架只规定组合语义，领域框架提供领域能力 | Core 不内置 Bellhop/Munk 等水声模型，领域能力由插件提供 | 高，都是通用底座 |
| 声明式组合 | 持久配置树描述期望 component/fiber 结构 | Blueprint Graph、函数资产和 Composite APKG 描述工作流与层级调用 | 中，声明对象和运行方式不同 |
| 显式依赖 | component 声明 inject/provide key | manifest、schema/type、pin、精确依赖锁和 public bindings | 中，Cordis 是运行时服务依赖，OpenOcean 主要是编译/准备期依赖 |
| 层级实例 | fiber 有 parent/child context | function/composite 调用形成 CallFrame 和嵌套 LanguageProgram | 中，生命周期传播语义不同 |
| 更新隔离 | HMR 识别受影响 entry 并事务式替换 | generation-safe catalog，旧运行持有旧 generation，新任务使用新 generation | 中，OpenOcean 是版本快照切换，不是 effect 撤销后原位重装 |
| 失败清理 | fiber dispose 撤销已登记 effects | worker 超时、协议错误、reset/health 失败时销毁进程；安装事务可回滚 | 低到中，只是目标相似 |

OpenOcean 对上述事实的本地依据：

- [FRAMEWORK_CANONICAL_DESIGN.md](../FRAMEWORK_CANONICAL_DESIGN.md) 描述 Graph → Compiler → ExecutionPlan → Runner → Runtime → Snapshot 主链、领域边界和 generation-safe reload。
- [SDK_AND_PLUGIN_INFRASTRUCTURE.md](../SDK_AND_PLUGIN_INFRASTRUCTURE.md) 描述 `.apkg`、安装注册表、多版本共存和 HotReload generation。
- [PROCESS_PLUGIN_RUNTIME.md](../PROCESS_PLUGIN_RUNTIME.md) 描述 one-shot/pool worker、版本化协议、reset/health 和故障销毁。
- [2026-09-18_FUNCTION_BLUEPRINT_CONTROL_PERFORMANCE.md](2026-09-18_FUNCTION_BLUEPRINT_CONTROL_PERFORMANCE.md) 记录函数蓝图、Composite、控制流和本轮验证状态。

## 核心区别

| 维度 | OpenOcean 当前实现 | Cordis 论文系统 | 判断 |
|---|---|---|---|
| 基本复用单元 | APKG 插件节点、`pure_function`/`procedure`、Composite Blueprint | component 的一次实例化是 fiber | 术语相近，抽象层不同 |
| 主执行模型 | 编译后的数据/exec 图、CallFrame、有限控制流、缓存与 Artifact | context 上的动态 component 生命周期和 service/coeffect 解析 | OpenOcean 是工作流执行器；Cordis 是动态组件容器 |
| 依赖绑定时机 | 运行准备前闭合依赖，锁定 plugin id、version、package digest、interface hash | 运行时按 key 解析；提供者变化会让消费者停用或重激活 | OpenOcean 更静态、可复现；Cordis 更动态 |
| 类型和版本 | pin schema/type、contract version、ABI、exact lock，可多版本共存 | 形式核心按 key；当前依靠 npm peer dependency 和 semver | OpenOcean 在包身份和接口锁定上更强 |
| 卸载语义 | 移除包、切换 catalog generation、结束/销毁 worker；没有通用 effect inverse ledger | component 卸载会自动执行累积 inverse，并先停用依赖者 | Cordis 的运行中卸载语义更完整 |
| 副作用 | 对框架拥有的安装事务、临时目录、worker、Artifact 有清理；插件任意外部副作用不能自动撤销 | 经 context 的 effect 必须返回 inverse；context 外 emission 同样不能精确撤销 | OpenOcean 尚无统一可逆 effect API；Cordis 也不是任意副作用魔法回滚 |
| 热更新 | `ReloadPolicy::kRestartSafe`，不可变包版本和 generation 快照；不做危险 DLL unload | 清理旧 fiber、重新导入模块、重建 fiber；失败则恢复缓存和旧 component | 两者安全策略不同 |
| 隔离 | 外部插件优先进程执行，限制协议/输出/超时并可杀进程；源码明确说明这是 fault containment，不是恶意代码 sandbox | 默认同一 TypeScript runtime；context 是 capability mediation，恶意代码需外部 sandbox | OpenOcean 的进程故障边界更强；两者都不应声称提供恶意代码沙箱 |
| 数据面 | ArtifactRef、schema、digest、大小、producer、缓存和 Snapshot provenance | 论文不定义大型科学数据 Artifact、节点结果缓存或运行快照 | OpenOcean 更贴合科学计算与审计 |
| 控制流 | 编译 Sequence/Branch/Loop/Failure/ParallelFork/Join，并保存 checkpoint | 生命周期状态机协调 component；不提供 Blueprint 控制流节点 | 不能用 Cordis 替换 OpenOcean 控制流编译器 |
| 性能证据 | 有 Release 实测和明确未通过项；热运行 Framework P95 仍高于 350 ms 门禁 | 论文明确没有定量开销比较 | 不能声称 Cordis 会让 Munk 更快，也不能拿 4000 插件推导低延迟 |

关键源码证据：

- 类型化函数契约：[cpp/include/openocean/blueprint/language.hpp](../../../../cpp/include/openocean/blueprint/language.hpp)
- 编译后的 callable、控制流、精确包依赖与 Composite call site：[cpp/include/openocean/compiler/execution_plan.hpp](../../../../cpp/include/openocean/compiler/execution_plan.hpp)
- exact dependency lock 校验：[cpp/src/plugin/runtime_resolver.cpp](../../../../cpp/src/plugin/runtime_resolver.cpp)
- restart-safe generation：[cpp/include/openocean/plugin/hot_reload.hpp](../../../../cpp/include/openocean/plugin/hot_reload.hpp)
- worker 复用身份和资源策略：[cpp/include/openocean/process/process_pool.hpp](../../../../cpp/include/openocean/process/process_pool.hpp)
- “fault containment，不是 sandbox”边界：[cpp/include/openocean/process/process_lifecycle.hpp](../../../../cpp/include/openocean/process/process_lifecycle.hpp)

在当前源码中搜索 `ctx.effect`、`revertible effect`、`reactive coeffect`、`coeffect` 和 effect/inverse 组合，没有发现 Cordis 等价公共契约。因此不能把 OpenOcean 的安装回滚、worker reset 或普通 RAII 清理描述成已经实现了论文的时间可组合性。

## 对 OpenOcean 的可取部分

建议吸收 Cordis 的机制，但保持独立层次：

1. 为框架拥有且确实可逆的资源增加 activation-scoped effect ledger，例如事件订阅、路由注册、临时目录、worker lease、服务注册和回调句柄。原子操作在登记时同时返回 cleanup，框架负责 LIFO 与幂等调用。
2. 增加独立的动态 service/capability registry，服务于未来长期事件、实时流和驻留组件。不要把它混入数据 pin 或精确 APKG 依赖锁。
3. 为动态服务提供 `inactive → activating → active → unloading → failed` 生命周期，并在 provider 消失时先让消费者停用。批处理工作流仍使用静态 ExecutionPlan。
4. 热更新可采用“新 generation 先验证/激活、再切流、失败回滚”的事务策略，同时保留不可变版本、精确 digest 和已开始运行的 generation pinning。
5. 不把写文件、网络发送、外部求解器状态等宣传成可逆。需要时使用 staged output、commit point 或显式 compensation，并写入 Snapshot。

不建议照搬统一任意 context。OpenOcean 的 schema/type、ArtifactRef、ExecutionPlan 和 Snapshot 是科学可复现性的核心；动态 capability context 应保持窄接口、可审计，并与节点数据面分开。

## 最终判断

如果目标是 Bellhop、Munk、RAM 等有限任务的搭积木、发布和复现，OpenOcean 当前的静态类型图、精确依赖闭包、进程 worker 与 provenance 路线更合适。若目标扩展到长期在线服务、实时流、事件插件和运行中无重启换件，Cordis 的 effect ledger、reactive dependency 和事务式 HMR 正好补上 OpenOcean 当前缺少的一层。

这两套设计更适合形成分层混合架构，而不是二选一。
