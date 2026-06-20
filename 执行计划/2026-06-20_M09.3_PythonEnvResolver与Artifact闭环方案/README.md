# M09.3 Python EnvResolver 与 Artifact 闭环方案

日期：2026-06-20
目标里程碑：M09 Python Worker Bridge
切片编号：M09.3
实现仓库：`E:\phD_sysu\Framework\OpenOcean-Framework`
文档仓库：`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

## 1. 背景判断

M09.1/M09.2 已经把 Python worker 定义为进程隔离模型，并明确：

```text
argv   = 启动参数
stdin  = 请求管道
stdout = 响应管道
stderr = 诊断日志
file   = 大数据 artifact 数据面
```

当前仍有两个收口缺口：

1. `PythonWorkerSpec.environment` 只是直接传给子进程，缺少可审计的环境解析层，后续多 Python 环境、多算法包、多 worker 并行时容易发生环境污染。
2. `PythonDataRef` 已支持 `npy_file/file_ref` 元数据校验，但 Runtime 写回 `RunContext` 时仍只写 inline payload，文件型输出会丢失 descriptor。

M09.3 只补桥接层基础设施，不拍定水声物理专属字段。水声字段仍应等算法契约稳定后在 M12/M13/M17/M18 做精细审计。

## 2. 目标

| 编号 | 工作项 | 验收 |
| --- | --- | --- |
| P01 | 新增 `PythonEnvResolver` | 可把 worker spec 解析为可执行 Python 路径、环境变量覆盖集和稳定 fingerprint |
| P02 | `PythonProcess` 使用解析后的环境 | 进程启动不再直接读裸 `spec.environment`，并保留原有 spec 兼容 |
| P03 | 并行环境隔离测试 | 两个互斥环境变量的 worker 并行运行，输出互不串扰 |
| P04 | Artifact descriptor 回写 `RunContext` | 非 JSON 输出写回完整 DataRef descriptor JSON，而不是空 payload |
| P05 | Artifact 安全校验增强 | 文件型 DataRef 必须在允许根目录内且文件存在 |
| P06 | 单元测试覆盖 | 环境解析、非法解释器、并行隔离、artifact 输出闭环均有正负例 |

## 3. 防御性约束

- `python_executable` 必须存在且是普通文件。
- 环境变量 key 必须非空，不能包含 `=` 或 NUL。
- 环境变量 value 不能包含 NUL。
- PATH/PYTHONPATH 注入只通过 resolver 进入子进程环境。
- artifact path 默认不允许绝对路径和 `..` 逃逸。
- artifact 必须落在 `staging_root` 或 `allowed_artifact_roots` 下。
- artifact DataRef 必须携带 `dtype`、`shape`；若文件缺失必须拒绝。
- stderr 仍只作为诊断日志，不变更为数据通道。

## 4. 非目标

- 不引入 pybind11 嵌入式调用。
- 不引入长期 Python worker pool。
- 不引入 socket/named-pipe/shared-memory 新 transport。
- 不做 Conda/venv 自动发现。
- 不拍定声压场、阵列、传播模型等水声专属字段。

## 5. 验证命令

```powershell
D:\cmake\bin\cmake.EXE --build build/gcc-debug --target test_python_worker -j 8
ctest --test-dir build/gcc-debug -R test_python_worker --output-on-failure --timeout 240 -V

D:\cmake\bin\cmake.EXE --build build/gcc-debug -j 8
ctest --test-dir build/gcc-debug --output-on-failure --timeout 240

D:\cmake\bin\cmake.EXE --build build/gcc-release -j 8
ctest --test-dir build/gcc-release --output-on-failure --timeout 240

D:\cmake\bin\cmake.EXE --build build/msvc-debug --config Debug --parallel 8
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 240
```

## 6. 完成判定

M09.3 完成后，Python Worker Bridge 应具备最小生产安全闭环：

```text
ExecutionPlan node
  -> PythonWorkerSpec
  -> PythonEnvResolver
  -> process + stdio pipe
  -> PythonWorkerResponse
  -> JSON payload or artifact descriptor
  -> RunContext
```

这意味着 M09 可以支撑后续算法 worker 接入，但专属物理数据契约仍不能在本切片内臆造。

## 7. 实施结果回写

实施时间：2026-06-20
实现提交范围：M09.3 Python EnvResolver、环境隔离与 artifact descriptor 闭环

### 7.1 已完成

- 新增 `python::PythonEnvironmentSpec` 和 `python::PythonResolvedEnvironment`。
- 新增 `python::PythonEnvResolver`，把 worker spec 解析为 canonical Python 可执行路径、环境变量覆盖集和稳定 `python-env-v1:*` fingerprint。
- `PythonWorkerSpec` 新增 `environment_spec`，并支持 JSON round-trip；旧的 `python_executable` 和 `environment` 字段继续保留兼容。
- `PythonProcess` 启动子进程时改为使用 resolver 解析后的解释器路径和环境。
- Python schema 增加 `environment_spec` 字段，使环境解析能力进入可审计契约面。
- `validate_python_environment_spec` 校验环境 id、解释器、环境变量 key/value、PATH/PYTHONPATH 注入路径。
- `validate_python_data_ref` 对 `npy_file/file_ref` 增强文件存在性校验，禁止只返回“看起来像 artifact”的空 descriptor。
- Runtime adapter 对非 JSON 输出写回完整 DataRef descriptor JSON 到 `RunContext`，不再丢失 artifact 元数据。
- Python mock worker 新增 `artifact` 模式，真实写入 `artifact_output.npy` 后返回文件型 DataRef。
- 新增并行环境隔离测试：两个互斥 `OO_MOCK_ENV` worker 并发运行，输出互不串扰。
- 新增 artifact descriptor 写回测试：`RunContext` 可取回 `schema_id/type_id/encoding/path/dtype/shape`。

### 7.2 验证结果

已通过：

```powershell
D:\cmake\bin\cmake.EXE --build build/gcc-debug --target test_python_worker -j 8
ctest --test-dir build/gcc-debug -R test_python_worker --output-on-failure --timeout 240 -V
# All tests passed (115 assertions in 22 test cases)

D:\cmake\bin\cmake.EXE --build build/gcc-debug -j 8
ctest --test-dir build/gcc-debug --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 42

D:\cmake\bin\cmake.EXE --build build/gcc-release -j 8
ctest --test-dir build/gcc-release --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 42

D:\cmake\bin\cmake.EXE --build build/msvc-debug --config Debug --parallel 8
ctest --test-dir build/msvc-debug -C Debug --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 42

D:\cmake\bin\cmake.EXE --build build/gcc-coverage --target test_python_worker -j 8
ctest --test-dir build/gcc-coverage -R test_python_worker --output-on-failure --timeout 240
# 100% tests passed, 0 tests failed out of 1
```

覆盖率说明：本机仍未安装 `lcov/genhtml`，因此未生成数字化 HTML 覆盖率报告；但 M09.3 新增功能路径均有单元测试断言覆盖，coverage 构建下的 `test_python_worker` 已通过。

### 7.3 未纳入边界

- 未实现 Conda/venv 自动发现。
- 未引入长期 worker pool。
- 未新增 socket/named-pipe/shared-memory transport。
- 未拍定水声物理专属字段。
- 未把 Python 环境 fingerprint 自动并入 Runtime cache key；当前仍要求 `PlanNode::adapter_id == PythonWorkerSpec::cache_identity`，后续可在 M10/M09 联动切片中把 environment fingerprint 纳入 cache identity 生成规则。

### 7.4 收口结论

M09.3 已把 Python Worker Bridge 从“能跑进程”推进到“环境可解析、并发可隔离、artifact 可回写”的最小生产安全闭环。

当前 M09 主线仍保持：

```text
argv      = process launch only
stdin     = request pipe
stdout    = response pipe
stderr    = diagnostic log only
artifact  = large data plane descriptor + file
```

这符合 UE5 蓝图式节点主线：图节点只看稳定契约，Python 算法作为隔离 worker 接入，不把解释器状态、包状态或文件型大数据偷偷揉进控制面。
