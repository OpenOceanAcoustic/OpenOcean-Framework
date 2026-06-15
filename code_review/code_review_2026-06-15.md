# OpenOcean Framework 代码细致化审阅与评审

评审日期：2026-06-15  
评审范围：`cpp/` 目录下的 C++ 基础设施、DAG 运行时、线程池、对象池、缓存、资源管理、CMake 构建与测试代码。  
评审口径：以可构建性、运行时正确性、资源安全、接口稳定性、测试有效性和后续插件化扩展风险为核心。

## 1. 总体结论

当前 `cpp/` 骨架已经具备模块雏形，包括 `base`、`runtime`、`concurrency`、`memory`、`cache`、`resource`、`logging`、`diagnostics` 等基础模块，方向符合 C++ First 的蓝图式 DAG 仿真平台建设目标。

但是，当前代码还不能作为稳定基础设施使用。最高风险集中在：

1. Windows/MSVC 构建失败。
2. DAG 执行器的依赖调度逻辑不完整，带依赖图会卡死。
3. DAG 任务生命周期管理存在泄漏。
4. DAG 执行结果统计错误，失败任务可能被计为成功。
5. 对象池存在空闲对象泄漏与复用语义不一致。
6. 线程池的超时、CPU/IO 分类和失败传播语义不可靠。
7. 缓存与资源管理存在路径安全、删除一致性和副作用读取问题。
8. 测试代码存在可移植性问题，且当前构建尚未进入单测阶段。

因此建议先冻结新功能开发，优先进入一次 M0 基础设施修复迭代，目标是：稳定构建、稳定测试、DAG 正确执行、基础资源无泄漏。

## 2. 本地验证结果

### 2.1 配置命令

```powershell
cmake -S cpp -B build_review
```

结果：配置成功。

### 2.2 构建命令

```powershell
cmake --build build_review --config Debug
```

结果：构建失败。

关键错误：

```text
cl : 命令行 error D8021: 无效的数值参数“/Wextra”
```

失败原因是 CMake 将 GCC/Clang 的 `-Wall`、`-Wextra` 等编译参数无条件传递给 MSVC `cl.exe`。

由于构建阶段失败，本次未能进入完整单元测试执行阶段。

## 3. P0 级问题：必须优先修复

### 3.1 MSVC 构建失败

相关文件：

- `cpp/cmake/OpenOceanCompilerSettings.cmake`
- `cpp/CMakeLists.txt`

问题位置：

- `OpenOceanCompilerSettings.cmake` 中无条件添加 GCC/Clang 警告参数。

现象：

```cmake
add_compile_options(
    -Wall
    -Wextra
    -Wpedantic
    -Wshadow
    -Wnon-virtual-dtor
    -Wold-style-cast
    -Wcast-align
    -Wunused
    -Woverloaded-virtual
    -Wconversion
    -Wsign-conversion
    -Wnull-dereference
    -Wdouble-promotion
    -Wformat=2
)
```

风险：

1. Windows/MSVC 环境无法构建。
2. 第三方库 Catch2、mimalloc 也会受到全局编译选项污染。
3. 后续 Agent 自动化实现、CI、开发者本地构建都会被阻断。

建议修复：

1. 按编译器拆分警告参数。
2. 不使用全局 `add_compile_options` 污染所有 target。
3. 优先对 `openocean_core` 使用 `target_compile_options`。
4. MSVC 使用 `/W4`、`/permissive-`、`/Zc:__cplusplus`。
5. GCC/Clang 使用 `-Wall`、`-Wextra`、`-Wpedantic` 等参数。

建议结构：

```cmake
function(oo_apply_compiler_warnings target_name)
    if(MSVC)
        target_compile_options(${target_name} PRIVATE
            /W4
            /permissive-
            /Zc:__cplusplus
            /Zc:preprocessor
        )
    else()
        target_compile_options(${target_name} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Wshadow
            -Wnon-virtual-dtor
            -Wold-style-cast
            -Wcast-align
            -Wunused
            -Woverloaded-virtual
            -Wconversion
            -Wsign-conversion
            -Wnull-dereference
            -Wdouble-promotion
            -Wformat=2
        )
    endif()
endfunction()
```

### 3.2 DAG 执行器不能正确执行带依赖图

相关文件：

- `cpp/src/runtime/dag_executor.cpp`
- `cpp/include/openocean/runtime/dag_executor.hpp`

问题位置：

- `prepare_tasks` 中只记录 `dependency_count`。
- 执行完成后没有递减下游节点依赖。
- 没有反向依赖表。
- 没有把新就绪节点重新放入 ready queue。

现有逻辑风险：

1. 初始无依赖节点可以执行。
2. 有依赖的后续节点永远不会入队。
3. `while (completed_count < plan.nodes.size())` 会一直等待。
4. 带依赖的 DAG 会卡死。

这与项目目标冲突非常大，因为平台核心就是 UE5 蓝图式工作流。对于声场模型、信号级仿真、寻优迭代、子工作流来说，依赖调度是最基础能力。

建议修复：

1. 构建 `node_id -> Task*` 映射。
2. 构建 `node_id -> dependents[]` 反向边。
3. 初始化每个节点的入度。
4. 将入度为 0 的节点加入 ready queue。
5. 节点完成后遍历其 dependents。
6. 对下游节点入度做原子递减。
7. 入度变为 0 时入队。
8. 增加环检测与无 ready 节点死锁检测。
9. 增加失败传播策略。

建议伪代码：

```cpp
for (const auto& node : plan.nodes) {
    indegree[node.id] = node.dependencies.size();
    for (const auto& dep : node.dependencies) {
        dependents[dep].push_back(node.id);
    }
}

for (const auto& node : plan.nodes) {
    if (indegree[node.id] == 0) {
        ready_queue.push(node.id);
    }
}

while (!ready_queue.empty() || running_count > 0) {
    auto node_id = ready_queue.pop();
    scheduler.submit([node_id] {
        auto status = run_node(node_id);

        if (!status.ok()) {
            mark_failed(node_id);
            propagate_skip_or_cancel(node_id);
            return;
        }

        for (auto next : dependents[node_id]) {
            if (--indegree[next] == 0) {
                ready_queue.push(next);
            }
        }
    });
}
```

### 3.3 DAG 任务生命周期泄漏

相关文件：

- `cpp/src/runtime/dag_executor.cpp`
- `cpp/include/openocean/memory/pooled_ptr.hpp`
- `cpp/include/openocean/memory/object_pool.hpp`

问题位置：

```cpp
task_ptr.release();
```

问题说明：

`release()` 释放智能指针所有权后，没有保存返回的裸指针，也没有明确归还到对象池。结果是任务对象失去所有权管理。

风险：

1. 每次 DAG 执行都会泄漏任务对象。
2. 长时间仿真、参数扫描、寻优迭代会快速放大泄漏。
3. Agent 自动跑批时会造成不可控内存增长。

建议修复：

1. 不允许裸 `release()` 后丢弃指针。
2. `DagExecutor` 应持有 `std::vector<PooledPtr<Task>>` 或任务 arena。
3. 如果任务生命周期属于一次执行，应由 `ExecutionFrame` 或 `RunSnapshot` 持有。
4. 任务执行结束后统一销毁或归还对象池。

建议结构：

```cpp
struct ExecutionFrame {
    std::vector<memory::PooledPtr<Task>> owned_tasks;
    std::unordered_map<NodeId, Task*> task_by_node;
    std::unordered_map<NodeId, std::vector<NodeId>> dependents;
};
```

### 3.4 DAG 执行结果统计错误

相关文件：

- `cpp/src/runtime/dag_executor.cpp`

问题位置：

```cpp
completed_count.fetch_add(1);
result.succeeded = completed_count.load();
result.all_succeeded = (result.succeeded == result.total_tasks);
```

问题说明：

当前逻辑中，任务失败后也会增加 `completed_count`。最终又把 `completed_count` 当成 `succeeded`。因此失败任务可能被统计为成功。

风险：

1. 批量仿真报告错误。
2. 参数寻优结果错误。
3. 上层工作流无法判断失败节点。
4. Agent 自动化验收会误判。

建议修复：

1. 拆分 `completed`、`succeeded`、`failed`、`cancelled`、`skipped`。
2. 每个节点保留最终状态。
3. `all_succeeded` 只能由 `failed == 0 && cancelled == 0 && skipped == 0 && succeeded == total_tasks` 得出。
4. 报告中保留首个错误、所有错误和失败节点列表。

建议结构：

```cpp
struct DagExecutionResult {
    std::size_t total_tasks = 0;
    std::size_t completed = 0;
    std::size_t succeeded = 0;
    std::size_t failed = 0;
    std::size_t cancelled = 0;
    std::size_t skipped = 0;
    bool all_succeeded = false;
    std::vector<NodeFailure> failures;
};
```

## 4. P1 级问题：影响稳定性与长期运行

### 4.1 ObjectPool 析构不释放空闲对象

相关文件：

- `cpp/include/openocean/memory/object_pool.hpp`

问题位置：

```cpp
~ObjectPool() {
    if (policy_.debug_checks) {
        if (stats_.current_in_use > 0) {
            ...
        }
    }
}
```

同时类中存在：

```cpp
std::stack<T*> idle_stack_;
```

以及：

```cpp
idle_stack_.push(new T());
```

问题说明：

对象池中的 idle 对象由裸指针保存。`trim()` 会 delete 多余对象，但析构函数没有释放 `idle_stack_` 中剩余对象。

风险：

1. 对象池销毁时泄漏所有空闲对象。
2. 长期仿真中池化对象越多，泄漏越明显。
3. 内存池作为基础设施模块不可信。

建议修复：

```cpp
~ObjectPool() {
    trim(0);

    if (policy_.debug_checks && stats_.current_in_use > 0) {
        diagnostics::DiagnosticSink::global().emit(...);
    }
}
```

进一步建议：

1. 用 `std::unique_ptr<T>` 或自定义 block 管理对象所有权。
2. 将对象存储和空闲索引分离。
3. 避免裸 `new/delete` 分散在多个路径。

### 4.2 ObjectPool 复用语义与 acquire 参数冲突

相关文件：

- `cpp/include/openocean/memory/object_pool.hpp`
- `cpp/tests/memory/test_object_pool.cpp`

问题说明：

当对象从 idle 栈复用时，`acquire(args...)` 的参数不会用于重新构造或赋值对象。释放时如果有 `reset()`，对象会被 reset；如果没有 reset，则默认构造。

测试中存在“连续 acquire/release 复用对象”的场景，期望第二次 `acquire(2)` 后对象值为 2。但当前实现路径不会满足这个语义。

需要明确产品级语义：

1. `acquire(args...)` 是否必须保证对象按 args 初始化？
2. 复用对象是否允许跳过构造以提高性能？
3. 对象池面向 POD buffer、任务对象，还是任意业务对象？

建议选择：

对于基础设施对象池，建议定义为：

1. `acquire(args...)` 必须返回按照 args 初始化后的对象。
2. 复用对象时执行析构 + placement new。
3. 只有显式声明 `ResettablePoolPolicy` 时才走 reset 快路径。
4. 若 placement new 可能抛异常，`release()` 不应为 `noexcept`，或必须捕获并安全处理。

### 4.3 ThreadPool 超时实现不可靠

相关文件：

- `cpp/src/concurrency/thread_pool.cpp`

问题位置：

```cpp
auto fut = std::async(std::launch::async, entry.function);
auto status = fut.wait_for(options_.task_timeout);
```

问题说明：

Worker 线程内部再次使用 `std::async(std::launch::async)`，会为任务额外创建线程。超时后只是增加 `timed_out_`，没有真正取消任务，也没有可靠回收任务。

风险：

1. 大量任务会产生大量额外线程。
2. 超时任务仍可能继续运行。
3. `std::future` 析构可能等待异步任务完成，导致超时无效。
4. 统计结果和真实执行状态不一致。

建议修复：

1. 线程池不负责强制杀死 C++ 函数。
2. 使用协作式取消：任务内部检查 `CancellationToken`。
3. `task_timeout` 只触发取消信号与状态标记。
4. 对需要硬超时的外部模型，应放到进程级 runner 中执行，由进程管理器终止。

建议分层：

```text
ThreadPool:
  负责普通 C++ callable 调度，不强杀线程。

ProcessRunner:
  负责 exe/plugin 子进程，支持 kill、timeout、stdout/stderr 捕获。

DagExecutor:
  负责把 timeout 策略转成 cancellation / process kill / node failed。
```

### 4.4 ThreadPool 的 IO/CPU 任务分类无效

相关文件：

- `cpp/include/openocean/concurrency/thread_pool.hpp`
- `cpp/src/concurrency/thread_pool.cpp`

问题说明：

接口层似乎区分 CPU worker 和 IO worker，但内部 `TaskEntry` 没有保存 `TaskKind`。IO worker 和 CPU worker 都从 `global_queue_` 获取任务，因此任务分类无法被真正执行。

风险：

1. IO 密集任务可能占用 CPU worker。
2. CPU 任务可能被 IO worker 执行。
3. 资源隔离策略失效。
4. 后续声场模型、文件数据源、网络水文数据源混合运行时不可控。

建议修复：

1. `TaskEntry` 添加 `TaskKind kind`。
2. CPU 和 IO 使用独立队列。
3. 或使用统一队列，但 worker 弹出时按 kind 过滤。
4. 暴露统计：CPU queue length、IO queue length、running CPU、running IO。

### 4.5 ThreadPool 模板头文件缺少必要 include

相关文件：

- `cpp/include/openocean/concurrency/thread_pool.hpp`

问题说明：

头文件中使用了：

```cpp
std::optional
std::runtime_error
```

但 include 列表中没有显式包含：

```cpp
#include <optional>
#include <stdexcept>
```

风险：

1. 当前可能因为间接 include 暂时通过。
2. 用户独立 include 该头文件时可能编译失败。
3. SDK 头文件不满足自包含原则。

建议修复：

所有 public header 必须满足 self-contained header 原则。建议增加 header compile test。

## 5. P1 级问题：缓存与资源管理

### 5.1 FileCacheStore 存在路径穿越风险

相关文件：

- `cpp/src/cache/cache_store.cpp`

问题位置：

```cpp
std::string dir = root_dir_ + "/" + key.node_name + "/" + hex.substr(0, 2);
```

问题说明：

`key.node_name` 直接进入路径，没有过滤：

1. `../`
2. `..\\`
3. `/`
4. `\\`
5. Windows 盘符
6. `:`
7. 控制字符

风险：

1. 缓存可写出 root_dir。
2. 插件名或节点名可破坏缓存目录。
3. 用户自定义模型接入时存在安全问题。

建议修复：

1. `node_name` 不直接作为目录。
2. 使用 `sanitize_component()`。
3. 或将 `node_name` 做 hash 后作为目录名。
4. 使用 `std::filesystem::weakly_canonical` 校验最终路径仍在 root 下。

### 5.2 exists/remove 存在读操作副作用

相关文件：

- `cpp/src/cache/cache_store.cpp`

问题位置：

```cpp
bool FileCacheStore::exists(const CacheKey& key) const {
    return file_exists(key_to_path(key));
}
```

`key_to_path()` 内部会创建目录：

```cpp
create_directories(dir);
```

问题说明：

一次 `exists()` 查询会创建目录。`remove()` 也会通过 `key_to_path()` 创建目录后再删除文件。

风险：

1. 只读查询改变文件系统。
2. 空缓存目录越来越多。
3. 并发查询时增加无意义 IO。

建议修复：

1. 拆分 `make_path()` 和 `ensure_parent_dir()`。
2. `put()` 才允许创建目录。
3. `get()`、`exists()`、`remove()` 不应创建目录。

### 5.3 POSIX 建目录使用 system

相关文件：

- `cpp/src/cache/cache_store.cpp`

问题位置：

```cpp
std::string cmd = "mkdir -p \"" + path + "\"";
return system(cmd.c_str()) == 0;
```

风险：

1. 路径包含引号时命令拼接失效。
2. 路径可控时存在命令注入风险。
3. 不利于跨平台错误处理。

建议修复：

使用：

```cpp
std::filesystem::create_directories(path, ec);
```

并返回结构化错误。

### 5.4 ResourceManager 删除失败被吞掉

相关文件：

- `cpp/src/resource/resource_manager.cpp`

问题位置：

```cpp
RemoveDirectoryA(dir_path.c_str());
rmdir(dir_path.c_str());
return true;
```

问题说明：

删除目录失败时，当前实现没有检查返回值。非空目录、权限不足、路径不存在等情况都会被吞掉。

风险：

1. 上层误以为资源已释放。
2. 临时目录残留。
3. 多轮仿真后磁盘垃圾堆积。

建议修复：

1. 使用 `std::filesystem::remove_all` 或 `remove`。
2. 返回删除结果和错误码。
3. 资源管理器内部不要静默忽略错误。
4. cleanup 报告失败项。

### 5.5 临时目录命名不够稳健

相关文件：

- `cpp/src/resource/resource_manager.cpp`

问题位置：

```cpp
static std::atomic<int> counter{0};
int id = counter.fetch_add(1, std::memory_order_relaxed);
```

问题说明：

临时目录名只依赖进程内静态计数器。进程重启后计数器归零，容易与历史残留目录冲突。

建议修复：

1. 目录名加入 PID。
2. 加入时间戳。
3. 加入随机数。
4. 创建失败时重试多个候选名。
5. 或直接使用 `std::filesystem::temp_directory_path` + UUID。

## 6. P2 级问题：测试与工程质量

### 6.1 测试 include 不完整

相关文件：

- `cpp/tests/cache/test_cache_store.cpp`
- `cpp/tests/resource/test_resource_manager.cpp`

问题说明：

`test_cache_store.cpp` 使用 `std::filesystem::remove_all`，但没有包含 `<filesystem>` 和 `<system_error>`。

`test_resource_manager.cpp` Windows 分支使用 `DWORD`、`GetFileAttributesA`，但没有包含 `<windows.h>`。POSIX 分支使用 `stat`、`S_ISDIR`，但没有包含 `<sys/stat.h>`。

建议修复：

1. 补齐 include。
2. 每个测试文件单独编译。
3. 加入 public header self-contained 检查。

### 6.2 CMake 使用 GLOB_RECURSE 管理源码

相关文件：

- `cpp/CMakeLists.txt`
- `cpp/cmake/OpenOceanTestSettings.cmake`

问题位置：

```cmake
file(GLOB_RECURSE OO_SOURCES "${OO_ROOT}/src/*.cpp")
```

风险：

1. 新增源码时 CMake 不一定自动重新配置。
2. Agent 自动生成文件后，构建系统可能没有纳入。
3. 源码边界不够显式。

建议：

短期可加 `CONFIGURE_DEPENDS`。  
长期建议核心库显式列出源文件，测试可以保留 glob 但加 `CONFIGURE_DEPENDS`。

### 6.3 Catch2 仍依赖 FetchContent 联网

相关文件：

- `cpp/CMakeLists.txt`

问题位置：

```cmake
FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
)
```

风险：

1. 离线环境无法构建。
2. CI 构建不稳定。
3. 依赖版本不可控。

建议：

1. 将 Catch2 本地化到 `cpp/third-party`。
2. 锁定版本。
3. 或使用包管理器并提供 lockfile。
4. 对科研平台建议优先本地化依赖，保证长期可复现。

### 6.4 源码与注释存在编码损坏

相关文件示例：

- `cpp/cmake/OpenOceanCompilerSettings.cmake`
- `cpp/tests/resource/test_resource_manager.cpp`
- 多个 C++ 注释与测试名称

现象：

出现大量 mojibake，例如：

```text
OpenOcean 缂栬瘧鍣ㄨ缃
榛樿鏋勯€?
```

风险：

1. 评审困难。
2. 文档生成质量下降。
3. Agent 理解代码成本增加。
4. 测试输出不可读。

建议：

1. 统一源码编码为 UTF-8。
2. CMake 文件、C++ 文件、Markdown 文件全部标准化。
3. 增加 `.editorconfig`。
4. CI 增加编码检查。

## 7. 架构层面的关键建议

### 7.1 DAG Runtime 应升级为平台核心

当前 `DagExecutor` 还像 MVP 原型。对于 OpenOcean 目标，DAG Runtime 应成为最严肃的核心模块，需要具备：

1. 拓扑排序。
2. 环检测。
3. 依赖就绪调度。
4. 并发调度。
5. 失败传播策略。
6. 取消传播策略。
7. 节点级日志。
8. 节点级指标。
9. RunSnapshot。
10. 缓存命中跳过。
11. 子工作流展开。
12. 迭代节点控制。
13. 可恢复执行。

建议将运行时拆分为：

```text
runtime/
  graph/
    graph.hpp
    graph_validator.hpp
    topological_sorter.hpp
    cycle_detector.hpp

  planner/
    execution_plan.hpp
    plan_builder.hpp
    plan_optimizer.hpp

  executor/
    dag_executor.hpp
    execution_frame.hpp
    node_runner.hpp
    failure_policy.hpp

  snapshot/
    run_snapshot.hpp
    node_snapshot.hpp
    event_log.hpp
```

### 7.2 基础设施需要先稳定，再承载插件系统

当前对象池、线程池、缓存、资源管理都还存在基础问题。如果在这个阶段直接叠加插件 SDK、热更新、子进程模型、Python/C++ 混合运行，会放大排查成本。

建议优先级：

1. 先修基础设施。
2. 再做 DAG 正确性。
3. 再做插件最小闭环。
4. 再做 UI 蓝图。
5. 最后做热更新、复杂寻优和分布式执行。

### 7.3 插件模型必须依赖稳定数据契约

后续模型插件可能包括：

1. Bellhop。
2. Kraken。
3. RAM。
4. 用户 C++ 动态库。
5. 用户 exe。
6. Python 包。
7. 数据源插件。
8. 信号处理算法插件。

这些插件的共同基础不是函数签名，而是数据契约：

1. Schema。
2. PinType。
3. Capability。
4. Manifest。
5. Runtime Adapter。
6. Result Artifact。

因此 DAG 执行器、缓存、资源管理必须先保证稳定，否则插件系统会建立在不稳定基础上。

## 8. 建议修复路线

### 8.1 第一阶段：恢复可构建性

目标：Windows/MSVC、Linux/GCC、Linux/Clang 至少一条链路稳定构建。

工作项：

1. 修 CMake 编译参数分支。
2. 避免全局编译参数污染第三方库。
3. 补齐测试 include。
4. 修复源码编码。
5. 本地化 Catch2 或锁定依赖。
6. 建立基础 CI 命令。

验收：

```powershell
cmake -S cpp -B build
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

### 8.2 第二阶段：修复基础设施内存与资源安全

目标：对象池、资源管理、缓存不泄漏、不越界、不产生意外副作用。

工作项：

1. 修 `ObjectPool` 析构释放。
2. 明确 `acquire(args...)` 复用语义。
3. 增加对象池泄漏测试。
4. 用 `std::filesystem` 重写缓存目录创建。
5. 过滤或 hash 缓存路径组件。
6. 修 `exists/remove` 副作用。
7. 修 ResourceManager 删除结果检查。
8. 临时目录改成唯一命名。

验收：

1. 对象池压力测试无泄漏。
2. 缓存路径穿越测试失败即拒绝。
3. cleanup 删除失败可被上层观测。

### 8.3 第三阶段：重写 DAG Executor MVP

目标：让 DAG 真正可以执行依赖图。

工作项：

1. 增加 graph validator。
2. 增加 cycle detector。
3. 增加反向依赖表。
4. 增加 ready queue。
5. 增加节点状态机。
6. 增加失败传播策略。
7. 增加取消传播策略。
8. 增加节点执行事件。
9. 增加 RunSnapshot。

验收测试：

1. 单节点图。
2. 链式图 A -> B -> C。
3. 菱形图 A -> B/C -> D。
4. 多根图 A/B -> C。
5. 失败节点图。
6. 取消图。
7. 环图。
8. 空图。
9. 依赖不存在图。

### 8.4 第四阶段：线程池语义收敛

目标：线程池成为可预期基础设施，而不是隐藏风险源。

工作项：

1. 补齐头文件 include。
2. 拆分 CPU/IO 队列。
3. 明确 submit 失败策略。
4. 去掉 worker 内部 `std::async` 超时方案。
5. 引入协作式取消。
6. 增加统计指标测试。
7. 增加 shutdown 行为测试。

### 8.5 第五阶段：建立代码质量门禁

目标：后续 Agent 可以安全接力开发。

工作项：

1. 引入格式化。
2. 引入 clang-tidy。
3. 引入 sanitizer 构建。
4. 引入 coverage。
5. 建立测试分层。
6. 建立模块 owner 文档。
7. 建立 public header self-contained test。

## 9. 建议新增测试清单

### 9.1 构建测试

1. MSVC Debug 构建。
2. MSVC Release 构建。
3. GCC Debug 构建。
4. Clang Debug 构建。
5. 不联网构建。

### 9.2 DAG 测试

1. 空图返回成功或明确错误。
2. 单节点执行成功。
3. 链式依赖按顺序执行。
4. 菱形依赖只执行一次。
5. 多根节点并发执行。
6. 下游等待上游完成。
7. 上游失败时下游跳过。
8. 节点抛异常时结果失败。
9. 取消 token 生效。
10. 环检测返回错误。
11. 不存在依赖返回错误。
12. 任务统计正确。

### 9.3 ObjectPool 测试

1. 析构释放所有 idle 对象。
2. acquire 参数复用语义。
3. reset 路径测试。
4. placement new 路径测试。
5. double release 检测。
6. max_capacity 边界。
7. allow_overflow 边界。
8. 多线程 acquire/release。
9. trim(0) 释放所有 idle。
10. 析构时仍有 in-use 对象的诊断。

### 9.4 ThreadPool 测试

1. submit 成功。
2. submit 拒绝。
3. future 异常传播。
4. CPU 队列只由 CPU worker 消费。
5. IO 队列只由 IO worker 消费。
6. shutdown 等待任务完成。
7. shutdown timeout 行为。
8. cancellation token 行为。
9. 统计指标准确。
10. 高并发压力测试。

### 9.5 Cache 测试

1. put/get 二进制往返。
2. content_type 保留。
3. exists 不创建目录。
4. remove 不创建目录。
5. node_name 路径穿越拒绝。
6. 非法路径字符拒绝或转义。
7. 并发 put/get。
8. 缓存损坏检测。

### 9.6 ResourceManager 测试

1. 创建唯一临时目录。
2. cleanup 删除标记目录。
3. cleanup 不删除未标记目录。
4. 删除失败可观测。
5. force_release_all 删除所有资源。
6. 非空目录删除策略明确。
7. 多 ResourceManager 实例不冲突。

## 10. 面向后续插件化的风险提醒

当前项目目标包括：

1. UE5 蓝图式 DAG 前端。
2. C++ First 基础设施。
3. 声场模型插件化。
4. 信号级仿真插件化。
5. 多源数据接入。
6. 用户自定义 exe / C++ / Python 模型接入。
7. 低代码工作流。
8. Agent 自动拆解工作项。

这些目标要求底层运行时必须非常稳。当前代码的问题如果不先修，会导致：

1. 工作流图复杂后死锁。
2. 插件失败后结果误判。
3. 参数扫描时内存泄漏。
4. 缓存污染或路径越界。
5. 临时资源残留。
6. Windows 开发者无法构建。
7. Agent 自动实现时不断踩基础设施问题。

因此不建议现在继续扩大模块数量。应先把基础设施做小、做准、做稳。

## 11. 推荐优先级列表

### 必须立即处理

1. 修 MSVC 构建失败。
2. 修 ObjectPool 析构泄漏。
3. 修 DAG 依赖调度。
4. 修 DAG 统计错误。
5. 修 DAG Task 生命周期。

### 第二优先级

1. 修 ThreadPool 头文件 include。
2. 修 ThreadPool CPU/IO 任务分类。
3. 移除 `std::async` 超时方案。
4. 修缓存路径安全。
5. 修 ResourceManager 删除失败吞错。

### 第三优先级

1. Catch2 本地化。
2. 源码编码统一。
3. CMake 源文件管理改进。
4. 增加 sanitizer。
5. 增加覆盖率门禁。

## 12. 建议的短期验收标准

在继续开发插件系统前，建议先达到以下标准：

1. Windows/MSVC Debug 构建通过。
2. Windows/MSVC Release 构建通过。
3. 全部单元测试通过。
4. DAG 链式图、菱形图、失败图、环图测试通过。
5. ObjectPool 压力测试无泄漏。
6. ThreadPool shutdown 测试稳定。
7. Cache 路径穿越测试通过。
8. ResourceManager 删除失败可报告。
9. Public header 自包含测试通过。
10. 编码检查通过。

## 13. 最终评审意见

项目方向正确，模块拆分也已经开始接近一个大型 C++ 仿真平台的基础形态。但当前实现还处在“骨架原型”阶段，不能直接承载复杂插件系统和蓝图式 DAG 工作流。

最关键的判断是：

**现在不应继续横向扩展功能，而应纵向打穿一条可靠主链路。**

建议主链路定义为：

```text
构建系统稳定
  -> 基础设施内存/资源安全
  -> DAG 正确执行
  -> 节点结果可信
  -> 单元测试覆盖核心失败路径
  -> 插件 SDK 最小闭环
  -> 蓝图 UI 接入
```

只有这条链路稳定后，后续的声场模型、信号仿真、参数寻优、多源数据、热更新和 Agent 自动化开发才有可靠基础。
