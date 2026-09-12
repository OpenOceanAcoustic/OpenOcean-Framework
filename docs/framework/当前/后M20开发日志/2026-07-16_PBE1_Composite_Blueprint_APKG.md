# 2026-07-16 PBE-05 Composite Blueprint APKG

状态：Implementing

## 目标

把可运行的 Workflow/Function Blueprint 封装为普通 `.apkg` 节点，使控制流和插件工作流能够递归复用、安装、调试和再次派生编辑。

## 实施前事实

- PBE-04/05 Hybrid Control Context 已通过 C++ 97/97、Python 29 passed/1 skipped、UI 36/36、Playwright 4/4。
- Project 已支持 workflow/function/interface assets、静态调用和 CallFrame。
- PackageSpec v1 仅支持 `native_worker` 与 `generic_cli`。
- Installer、Runtime resolver 和 Studio Node Template 尚不能识别 Blueprint Program package。

## 实施顺序

1. PackageSpec v2、公共接口映射和 dependency lock。
2. Builder 引用模式、递归 bundle 和依赖 DAG。
3. Installer 递归验证、原子安装和 rollback。
4. installed composite resolver、CallFrame 编译运行和审计事实。
5. Engine、AppHost、FastAPI 高层接口。
6. Studio 展开、自动派生、构建与安装体验。
7. OOB Pipeline 真实 E2E、覆盖率和发行认证。

## 不可变边界

- `.apkg` 是不可变发布物，不能原地编辑。
- 复合包不获得 Graph 跳转权限；ExecutionToken 不进入 Stable ABI。
- Core 不理解 OOB、SHD 或其他水声物理字段。
- Runtime 不直接执行嵌套 ZIP；Installer 先验证并规范化安装。
- 前端只能调用 Engine/FastAPI 高层契约，不自行生成 package 或 dependency lock。

## 本轮完成事实

- 已实现 PackageSpec v2、公共接口映射、精确依赖锁与递归 bundle。
- 已实现递归安装验证、installed composite resolver、CallFrame 编译与运行。
- 已实现对锁定 native worker / generic CLI 依赖的精确运行时装配。
- 已实现 Engine、AppHost、FastAPI 的 inspect、dependency graph、derive、build、validate 契约。
- 已实现 Studio 复合包检查、派生、项目资产发布与 Official Builder 调用。
- 已实现根包及递归依赖逐项 Snapshot 审计事实；不再只保存不可解释的 dependency lock digest。
- 已新增真实浏览器 OOB Pipeline E2E，并保留原 OOB 双插件 E2E 作为兼容门禁。

## 验证记录

```text
C++ build: passed
C++ CTest: 97/97 passed
Python: 30 passed, 1 skipped
UI unit: 14 files / 40 tests passed
UI production build: passed
Playwright: 4/4 passed
Real OOB Playwright: 2/2 passed
```

真实复合链路：

```text
OOB Compute + OOB SHD Writer project workflow
-> Official Builder
-> openocean.project.oob.pipeline@1.0.0 .apkg
-> install
-> one Composite.Run node
-> child CallFrame
-> locked OOB process plugins
-> real SHD
-> RunSnapshot dependency facts + Trace
```

## 剩余门禁

本轮未执行 LCOV、branch coverage、clang-cl ASAN 和 WSL UBSAN。因此功能链已经闭环，但生产认证仍未完成，状态继续为 `Implementing`。
