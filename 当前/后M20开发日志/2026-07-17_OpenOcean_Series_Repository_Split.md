# 2026-07-17 OpenOcean Series Repository Split

Status: Local Implementation Verified; Remote Publication Pending

## Code Facts

- Framework 在 `d777250` 建立不重写历史的拆分基线。
- `py/` 与 `ui/` 使用 `git subtree split` 提取历史。
- Service、Studio 与 Distribution 已建立独立 Git 仓库和独立 `VERSION`。
- Framework 发布 `openocean.app_host.control.v1`；Service 发布 `openocean.service.rest.v1`；Studio 锁定 OpenAPI；Distribution 发布 `openocean.distribution.lock.v1`。
- Framework 最终提交 `5b69fbe` 不再维护 FastAPI、Studio 与产品发行脚本，并将 SDK stub 路径限制为短可审计名称。
- Service `8ae71b5` 将 OpenAPI 固化为跨平台确定性 LF 字节；Studio `7074a07` 锁定该制品并验证生成 DTO 后工作区无差异。
- Bellhop 插件仓库后续以 `OpenOcean-Framework-Plugin-Bellhop` 固化 SDK-only Reference Domain Plugin 边界；当前身份提交为 `3fb89a2`。

## Design Boundary

- 生产控制链仍为 AppHost NDJSON，不引入 pybind。
- Distribution 是唯一产品组装者。
- 拆仓不改变 Runner、RunSnapshot、Stable ABI 或进程插件安全边界。
- OOB/SHD 领域语义不进入 Framework Core。
- 现有 Framework 公开历史不重写；新仓初期设为 Private。

## Acceptance Evidence

- Framework：CTest 97/97。
- Service：fresh clone pytest 42 passed、1 intentional skip；PyInstaller onedir smoke 通过。
- Studio：Vitest 55/55；production build 通过。
- OOB：外部 SDK 构建、APKG certification 与测试 3/3。
- Distribution：最终 lock 提交 `60f03bf` 通过四组件 source-archive 与 OpenAPI SHA 校验。
- OOB Compute `full` 与 SHD Writer `health` APKG 认证通过，最终 active lease、worker 和 shared allocation 均为零。
- 便携 ZIP 为 83,229,326 bytes，SHA256 为 `7a4ae29ef22991795fece47fba47ba904ebf751110bea6d384446cb697222d7e`。
- 真实 Studio OOB -> SHD 浏览器链路生成 4,092,088 bytes 的 SHD；Snapshot、Report、资源归零、优雅关闭和移动目录后重启均通过。

## Follow-ups

- 用户完成 `gh auth login` 后创建并推送三个 Private 仓库。
- PBE-09B 继续负责覆盖率、sanitizer、MSVC、长时 soak 和许可证。
