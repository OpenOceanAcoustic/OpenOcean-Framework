# 2026-06-27 SharedArtifact Data Plane + Bellhop apkg v1

## Status

已实现并完成定向测试，待提交。

## Summary

本切片把“进程级插件安全隔离”和“大数据由框架托管”拆开处理：

- 插件仍然是进程级 worker，不回退到 DLL/in-process。
- 大输出不由插件自造共享内存，也不允许插件随意落盘作为运行事实源。
- 插件通过 `openocean.process_worker.v2` 向 Framework 申请 `SharedArtifact`，由 Framework 分配、限额、追踪、提交 digest，并把 descriptor 写入运行链路。
- Bellhop 首版 `.apkg` 已能由 SDK builder 生成，并把 `OpenOceanBellhopWorker.exe` 与 `libwinpthread-1.dll` 打入 `.apkg/runtime/`。

## Code Facts

Framework 新增/修改：

- `cpp/include/openocean/artifact/shared_artifact_store.hpp`
- `cpp/src/artifact/shared_artifact_store.cpp`
- `cpp/include/openocean/artifact/artifact_transport.hpp`
- `cpp/src/artifact/artifact_transport.cpp`
- `cpp/include/openocean/process/process_pool.hpp`
- `cpp/src/process/process_pool.cpp`
- `cpp/src/process/protocol_worker_runtime.cpp`
- `cpp/include/openocean/plugin/sdk.hpp`
- `cpp/src/plugin/sdk.cpp`
- `cpp/tools/openocean_plugin_builder/main.cpp`
- `cpp/tests/unit/artifact/test_shared_artifact_store.cpp`
- `cpp/tests/unit/process/test_process_pool.cpp`
- `cpp/tests/unit/plugin/test_sdk_toolchain.cpp`

Bellhop 新增/修改：

- `include/OpenOceanBellhopInterface2D.h`
- `src/module/json_in_out.cpp`
- `src/plugin/bellhop_process_worker.cpp`
- `CMakeLists.txt`

Generated artifact:

- `E:\phD_sysu\Framework\OpenOcean-Bellhop\build\apkg\openocean.acoustic.bellhop2d-0.1.0.apkg`

## Design Boundary

本切片不定义统一水声物理 payload。Bellhop 的物理字段仍由 Bellhop 插件自己的 `bellhop_payload` / `Bellhop2DInputView` 管理。

本切片不承诺 Bellhop 内部数值数组的最终零拷贝布局。当前 Bellhop worker 的 v1 策略是：

```text
Bellhop payload over NDJSON
  -> Bellhop in-memory JSON parse
  -> Bellhop run
  -> controlled native output materialization (.shd/.ray/.arr)
  -> framework-owned shared artifact containing native file bytes
  -> run_result JSON returns descriptor + summary
```

这不是最终最高性能路径，但它已经满足：

- 进程隔离；
- Framework 分配共享内存；
- Framework 记录 digest / bytes / generation；
- `.apkg` 自包含 worker runtime；
- 不让插件绕过 Runner/ProcessPool/RunSnapshot 的产品边界。

后续要做到真正“声压场/到达结构/声线结构直接写共享内存”，必须先拍定 Bellhop 输出结构的稳定二进制 layout 与 schema。

## Acceptance

已执行：

```text
cmake --build --preset gcc-debug
ctest --preset gcc-debug -R "test_sdk_toolchain|test_shared_artifact_store|test_process_pool" --output-on-failure
cmake -S OpenOcean-Bellhop -B build/openocean-worker-gcc -G Ninja ... -DBUILD_AS_OPENOCEAN_WORKER=ON
cmake --build build/openocean-worker-gcc --target OpenOceanBellhop_process_worker
openocean_plugin_builder bellhop --output ...openocean.acoustic.bellhop2d-0.1.0.apkg --worker ...OpenOceanBellhopWorker.exe
openocean_plugin_builder inspect ...openocean.acoustic.bellhop2d-0.1.0.apkg
```

结果：

- Framework 定向测试 3/3 通过。
- Bellhop worker 可独立响应 `init/shutdown` NDJSON。
- Bellhop worker 对非法 `RunType` 返回结构化失败，不再默默降级为 Ray。
- `.apkg` inspect 成功，包含 `manifest/schema/stubs/samples/runtime/digests`，runtime 中包含 worker exe 和 `libwinpthread-1.dll`。

## Follow-ups

- Framework 工具自身的 MSYS2 runtime DLL 分发还需要统一 post-build/install 策略；本轮 builder 通过 UCRT PATH 验证。
- Bellhop 真正的 numeric shared layout 需要另起算法插件契约切片。
- 后续 E2E 应让 Runner + ProcessPool 直接启动 `.apkg/runtime/OpenOceanBellhopWorker.exe`，并把 RunSnapshot/HTML report 中的 artifact descriptor 作为验收事实源。
