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
