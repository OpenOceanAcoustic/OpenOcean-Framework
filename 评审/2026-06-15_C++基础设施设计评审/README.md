# OpenOcean C++ 基础设施设计评审文档

## 1. 文档目标

本文档用于评审 OpenOcean C++ First 架构中的基础设施层，包括对象池、线程池、内存池、任务调度、资源生命周期、日志诊断、缓存、错误模型和测试门禁。

基础设施层不直接实现 Bellhop、Kraken、RAM 等具体声场模型，也不直接实现信号算法。它负责给这些模型和算法提供稳定、可复用、可审计的底座。

## 2. 总体定位

```text
OpenOcean Infrastructure
  = Core Types
  + Memory Management
  + Object Lifetime
  + Concurrency
  + Task Runtime
  + Resource Management
  + Logging And Diagnostics
  + Cache And Fingerprint
  + Error Model
  + Test And Benchmark Harness
```

基础设施层必须满足：

- 不依赖 UI。
- 不依赖具体声学模型。
- 不依赖 Python 运行时。
- 可以被 CLI、Runner API、插件系统和 DAG Runtime 复用。
- 关键模块测试覆盖率目标为 95%。

## 3. 目录建议

```text
cpp/
  include/openocean/
    base/
    memory/
    concurrency/
    resource/
    diagnostics/
    logging/
    cache/
    runtime/
  src/
    base/
    memory/
    concurrency/
    resource/
    diagnostics/
    logging/
    cache/
    runtime/
  tests/
    memory/
    concurrency/
    resource/
    diagnostics/
    cache/
    runtime/
```

## 4. 基础错误模型

### 4.1 关键类

- `base::Status`
- `base::ErrorCode`
- `base::Error`
- `base::Result<T>`
- `diagnostics::Diagnostic`
- `diagnostics::DiagnosticSink`

### 4.2 设计原则

C++ 核心层建议优先使用 `Result<T>` 返回可恢复错误，避免在高频路径依赖异常。插件边界、C ABI、外部 EXE 调用必须使用显式错误码和错误消息。

### 4.3 评审要点

- 错误能否携带模块、节点、字段路径和建议修复方式。
- C ABI 是否避免跨边界抛异常。
- Runtime 是否能区分用户错误、模型错误、系统错误和取消。

## 5. 对象池

### 5.1 目标

对象池用于复用生命周期短、构造频繁、大小相对稳定的对象，例如 Task、Diagnostic、ExecutionEvent、小型 Buffer 元数据。

### 5.2 关键类

- `memory::ObjectPool<T>`
- `memory::PooledPtr<T>`
- `memory::ObjectPoolStats`
- `memory::PoolPolicy`

### 5.3 设计细节

- 对象池必须明确所有权，不允许裸指针逃逸。
- `PooledPtr<T>` 归还对象时应调用 reset/clear 钩子。
- 池应支持最大容量，避免长时间运行后无限增长。
- Debug 模式应能检测重复归还和 use-after-return。

### 5.4 适用场景

- Runtime 任务对象。
- 调度事件。
- 诊断消息。
- 小型临时上下文。

### 5.5 不适用场景

- 大型数值数组。
- 生命周期跨运行的缓存对象。
- 插件返回且所有权不清晰的对象。

## 6. 内存池

### 6.1 目标

内存池用于管理声场和信号仿真中的大规模临时缓冲，减少频繁分配释放带来的性能抖动。

### 6.2 关键类

- `memory::MemoryPool`
- `memory::Buffer`
- `memory::BufferView`
- `memory::Arena`
- `memory::AllocationStats`
- `memory::MemoryBudget`

### 6.3 设计细节

- 区分小对象池和大缓冲池。
- 支持按 RunContext 绑定的 Arena，运行结束整体释放。
- 支持对齐分配，满足 FFT、SIMD、矩阵库需求。
- 支持内存预算，超过预算时返回结构化错误。
- 大数组与 Tensor 之间应通过视图减少复制。

### 6.4 评审要点

- 是否能统计每次运行的峰值内存。
- 是否能定位内存泄漏和异常增长。
- 是否能支持未来 GPU 或异构内存扩展。

## 7. 线程池

### 7.1 目标

线程池用于 DAG Runtime 的任务并行、外部命令等待、报告生成和轻量后台任务。

### 7.2 关键类

- `concurrency::ThreadPool`
- `concurrency::TaskQueue`
- `concurrency::WorkStealingQueue`
- `concurrency::Future<T>`
- `concurrency::CancellationToken`
- `concurrency::Latch`

### 7.3 设计细节

- 支持固定线程数和配置化线程数。
- 支持任务优先级。
- 支持取消传播。
- 支持工作窃取作为后续优化，不作为 M0 必需项。
- 线程池不能直接理解蓝图节点，只执行 Runtime 任务。

### 7.4 评审要点

- 死锁风险。
- 取消是否及时。
- 插件阻塞是否拖垮核心调度。
- 外部 EXE 等待是否独占计算线程。

## 8. 任务调度

### 8.1 关键类

- `runtime::DagExecutor`
- `runtime::Scheduler`
- `runtime::Task`
- `runtime::TaskState`
- `runtime::RunContext`
- `runtime::ExecutionEvent`

### 8.2 状态机

```text
Pending -> Ready -> Running -> Succeeded
                         | -> Failed
                         | -> Cancelled
                         | -> SkippedByCache
```

### 8.3 评审要点

- DAG 依赖是否严格。
- 失败传播策略是否明确。
- 缓存命中是否仍记录 provenance。
- 控制流展开后是否仍能追踪每次迭代。

## 9. 资源管理器

### 9.1 目标

统一管理插件句柄、外部进程、临时目录、文件句柄、缓存目录和运行产物。

### 9.2 关键类

- `resource::ResourceManager`
- `resource::ScopedTempDir`
- `resource::FileHandle`
- `resource::ProcessHandle`
- `resource::PluginHandle`
- `resource::ResourceLease`

### 9.3 设计原则

所有资源必须有明确 owner。运行取消、失败或异常退出时，资源管理器应负责清理可清理资源，并保留需要审计的运行产物。

## 10. 日志与诊断

### 10.1 关键类

- `logging::Logger`
- `logging::LogEvent`
- `logging::LogSink`
- `diagnostics::Diagnostic`
- `diagnostics::DiagnosticCode`
- `diagnostics::DiagnosticSink`

### 10.2 日志分层

- 系统日志。
- 运行日志。
- 节点日志。
- 插件日志。
- 外部 EXE stdout/stderr 日志。

### 10.3 评审要点

- 日志是否可绑定 RunId 和 NodeId。
- 错误是否能回到 UI 定位节点。
- 是否支持脱敏。
- 是否支持报告导出。

## 11. 缓存与指纹

### 11.1 关键类

- `cache::Fingerprint`
- `cache::FingerprintBuilder`
- `cache::CacheKey`
- `cache::CacheStore`
- `cache::CachePolicy`

### 11.2 设计原则

缓存指纹必须包含输入参数、上游输出摘要、插件版本、Schema 版本和运行环境摘要。任何影响结果语义的因素都必须进入指纹。

## 12. 测试策略

### 12.1 单元测试

- 对象池生命周期。
- 内存池分配释放。
- 线程池并发调度。
- 取消传播。
- 资源自动释放。
- 缓存指纹稳定性。
- 错误模型。

### 12.2 压力测试

- 大量小任务。
- 大数组频繁分配。
- 外部命令超时。
- 插件加载卸载。

### 12.3 回归测试

- 最小 DAG。
- 缓存命中 DAG。
- 失败 DAG。
- 取消 DAG。

## 13. 风险清单

| 风险 | 影响 | 缓解 |
| --- | --- | --- |
| 对象池所有权不清晰 | use-after-free | 使用 `PooledPtr` 和 Debug 检查 |
| 线程池阻塞 | 调度停滞 | 区分计算线程和 IO 等待线程 |
| 内存池无限增长 | 长时间运行内存膨胀 | 预算和统计 |
| C ABI 错误处理不一致 | 插件崩溃难定位 | 统一错误码和消息 |
| 缓存指纹遗漏字段 | 错误复用结果 | 指纹审计测试 |

## 14. 评审结论

基础设施层应作为 OpenOcean 的第一批稳定模块实现。推荐先完成错误模型、线程池、对象池、资源管理、日志诊断和最小 DAG Runtime，再逐步补充内存池优化、缓存指纹和性能压测。

## 15. 基础设施对象关系

```text
Runner API
  |
  v
DagExecutor ---- Scheduler ---- ThreadPool
  |                  |              |
  |                  |              v
  |                  |        TaskQueue
  |                  |
  v                  v
RunContext ---- ResourceManager ---- ScopedTempDir / ProcessHandle / PluginHandle
  |
  +---- MemoryPool / ObjectPool
  |
  +---- CacheStore / FingerprintBuilder
  |
  +---- DiagnosticSink / Logger
  |
  v
ProvenanceWriter ---- RunSnapshot
```

该关系要求基础设施对象不能互相形成不可控强依赖。推荐依赖方向为：

```text
base <- diagnostics <- logging
base <- memory
base <- concurrency
base <- resource
base <- cache
base <- runtime
runtime -> memory / concurrency / resource / cache / diagnostics
provenance -> runtime event / cache metadata / diagnostics
```

禁止让 `memory`、`concurrency`、`base` 反向依赖 Runtime、Plugin 或 UI。

## 16. 类级别设计清单

| 模块 | 类 | 职责 | 线程安全 | 测试重点 |
| --- | --- | --- | --- | --- |
| base | `Status` | 表达成功/失败 | immutable | 错误码、消息、比较 |
| base | `Result<T>` | 值或错误 | immutable after return | move-only 类型、错误传播 |
| memory | `ObjectPool<T>` | 复用小对象 | configurable | 重复归还、容量上限 |
| memory | `PooledPtr<T>` | 池对象 RAII | owner-only | 析构归还、移动语义 |
| memory | `MemoryPool` | 大缓冲分配 | synchronized or context-local | 对齐、预算、峰值统计 |
| concurrency | `ThreadPool` | 执行并行任务 | thread-safe | 并发、取消、析构等待 |
| concurrency | `TaskQueue` | 任务队列 | thread-safe | FIFO/优先级、阻塞唤醒 |
| resource | `ResourceManager` | 管理运行资源 | run-context scoped | 失败清理、保留产物 |
| diagnostics | `DiagnosticSink` | 收集诊断 | thread-safe | 多线程写入、排序 |
| logging | `Logger` | 结构化日志 | thread-safe | RunId/NodeId 绑定 |
| cache | `FingerprintBuilder` | 稳定摘要 | stateless preferred | 字段顺序、版本变化 |
| cache | `CacheStore` | 缓存读写 | backend-dependent | 损坏文件、并发读写 |
| runtime | `DagExecutor` | 执行计划 | one run per context | 状态机、失败传播 |
| runtime | `RunContext` | 运行上下文 | run-scoped | 生命周期、取消、资源释放 |

## 17. 对象池详细接口建议

```cpp
template <class T>
class ObjectPool {
public:
    explicit ObjectPool(PoolPolicy policy);

    template <class... Args>
    PooledPtr<T> acquire(Args&&... args);

    void release(T* object) noexcept;
    ObjectPoolStats stats() const noexcept;
    void trim(std::size_t target_capacity);
};
```

### 17.1 必须处理的边界

- `acquire` 构造失败时不能泄漏 slot。
- `release(nullptr)` 应被拒绝或安全忽略，策略必须明确。
- 同一对象重复 release 必须在 Debug 模式报错。
- Pool 析构时仍有对象未归还，Debug 模式必须报告。
- 对象归还时必须清理上一轮状态。

### 17.2 测试用例

| 用例 | 预期 |
| --- | --- |
| 连续 acquire/release 10000 次 | 无泄漏，stats 正确 |
| acquire 后移动 `PooledPtr` | 只归还一次 |
| 对象构造抛错或返回失败 | 池状态不损坏 |
| 超过最大容量 | 按策略丢弃或报错 |

## 18. 内存池详细接口建议

```cpp
class MemoryPool {
public:
    Buffer allocate(std::size_t bytes, std::size_t alignment);
    void release(Buffer&& buffer) noexcept;
    AllocationStats stats() const noexcept;
    void set_budget(MemoryBudget budget);
};
```

### 18.1 分配策略

建议分三层：

1. 小块固定 bucket：适合频繁小缓冲。
2. 大块 arena：适合一次 Run 内的临时数组。
3. 直通系统分配：适合超大对象或不可复用对象。

### 18.2 声学场景

- 声压场二维/三维矩阵。
- 频域传递函数数组。
- 时域信号缓冲。
- 多接收阵列批量结果。
- 中间 FFT 缓冲。

### 18.3 评审问题

- 是否支持 `double`、`complex<double>`、SIMD 对齐。
- 是否允许 Tensor 视图引用池内存。
- Run 结束后是否能整体释放 arena。
- 缓存对象是否禁止引用临时 arena。

## 19. 线程池详细接口建议

```cpp
class ThreadPool {
public:
    explicit ThreadPool(ThreadPoolOptions options);

    TaskHandle submit(TaskPriority priority, TaskFunction fn);
    void request_stop();
    void wait_idle();
    ThreadPoolStats stats() const;
};
```

### 19.1 调度策略

MVP 可以采用全局队列 + 固定线程数。后续再引入 work stealing，避免过早复杂化。

### 19.2 任务分类

| 类型 | 示例 | 是否占用计算线程 |
| --- | --- | --- |
| CPU 计算 | 信号合成、数组转换 | 是 |
| IO 等待 | 文件读写、外部 EXE 等待 | 不建议 |
| 插件调用 | C++ 插件节点 | 视插件声明 |
| 报告生成 | HTML 渲染 | 可低优先级 |

外部进程等待不应长期占用计算线程。可以用单独 IO executor 或 async wait 封装。

## 20. Runtime 状态机细化

```text
Created
  -> Pending
  -> Ready
  -> Running
  -> Succeeded
  -> Failed
  -> Cancelled
  -> SkippedByCache
```

### 20.1 状态转移规则

| From | To | 条件 |
| --- | --- | --- |
| Pending | Ready | 所有数据依赖满足 |
| Ready | Running | Scheduler 分配执行资源 |
| Running | Succeeded | 节点执行成功 |
| Running | Failed | 节点返回错误或抛出不可恢复异常 |
| Pending/Ready/Running | Cancelled | RunContext 收到取消 |
| Pending | SkippedByCache | 缓存命中且策略允许跳过 |

### 20.2 失败传播策略

- 默认策略：上游失败，下游依赖节点标记为 skipped due to failed dependency。
- 可选策略：独立分支继续执行。
- 控制流策略：循环内失败可按策略停止当前循环或整个运行。

## 21. 资源生命周期策略

### 21.1 资源分类

| 资源 | 生命周期 | 清理策略 |
| --- | --- | --- |
| 临时输入文件 | 节点执行期间 | 成功后清理，失败可保留 |
| 外部 EXE 输出 | 节点执行后 | 进入 artifact 或清理 |
| 插件动态库句柄 | PluginRegistry 生命周期 | 热更新安全点释放 |
| Python Worker 进程 | 插件或运行期间 | 空闲回收或运行结束关闭 |
| Cache 文件 | 跨运行 | 按策略清理 |
| Report 文件 | 跨运行 | 由用户或保留策略管理 |

### 21.2 失败时处理

失败时不应立即删除所有临时目录。建议：

- 默认保留失败节点 staging 目录。
- 成功节点临时目录可清理。
- RunSnapshot 记录保留路径。
- CLI 提供 `--keep-temp` 和 `--clean-temp`。

## 22. 日志诊断格式

建议诊断结构：

```json
{
  "severity": "error",
  "code": "OO-COMPILER-TYPE-001",
  "message": "Pin type mismatch",
  "run_id": "run-001",
  "node_id": "node-bellhop",
  "pin_id": "input-ssp",
  "field_path": "environment.sound_speed_profile",
  "suggestion": "Insert PressureFieldToTransferFunction node"
}
```

评审要求：

- `code` 稳定，便于文档和 UI 映射。
- `message` 给人看。
- `field_path` 给表单定位。
- `suggestion` 给低代码用户下一步操作。

## 23. 性能预算建议

| 场景 | 预算 |
| --- | --- |
| 加载 100 个节点 Manifest | 小于 300 ms |
| 编译 100 节点工作流 | 小于 500 ms |
| 调度 1000 个 mock task | 小于 1 s |
| RunSnapshot 写出 | 小于 运行总时间 5% |
| 缓存指纹计算 | 小于 节点执行时间 5%，极快节点除外 |

这些预算不是最终性能指标，而是早期评审红线。超过红线时必须说明原因。

## 24. Agent 实现任务拆分

| 任务 | 输出 |
| --- | --- |
| INFRA-01 错误模型 | `Status`、`Result<T>`、错误码测试 |
| INFRA-02 对象池 | `ObjectPool<T>`、`PooledPtr<T>`、生命周期测试 |
| INFRA-03 内存池 | `MemoryPool`、`Buffer`、预算测试 |
| INFRA-04 线程池 | `ThreadPool`、`TaskQueue`、并发测试 |
| INFRA-05 资源管理 | `ResourceManager`、临时目录、句柄测试 |
| INFRA-06 日志诊断 | `Logger`、`DiagnosticSink`、格式测试 |
| INFRA-07 缓存底座 | `Fingerprint`、`CacheStore`、稳定性测试 |
| INFRA-08 Runtime 接入 | `DagExecutor` 接入上述基础设施 |

## 25. 最终评审清单

- 公共 API 是否足够小。
- 模块依赖方向是否正确。
- 是否存在隐藏全局状态。
- 是否支持取消和失败清理。
- 是否记录 RunId、NodeId、PluginId。
- 是否有 Debug 检查。
- 是否有压力测试。
- 是否有跨平台路径处理。
- 是否有 Windows 下外部进程测试。
- 是否有覆盖率报告。
