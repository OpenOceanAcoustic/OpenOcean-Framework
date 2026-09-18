# OpenOcean Framework 单仓迁移

日期：2026-09-13。当前开发仓库：`OpenOceanAcoustic/OpenOcean-Framework`（Private）。

## 结构与边界

| 原组件 | 当前目录 | 持续承担的职责 |
| --- | --- | --- |
| Core | 根 CMake、`cpp/`、`cmake/` | 引擎、AppHost、SDK、原生工具 |
| Service | `service/` | FastAPI 和 AppHost 进程控制 |
| Studio | `studio/` | 独立前端构建、REST 客户端 |
| Distribution | `distribution/` | 发行组装、认证和真实产品 E2E |
| Docs | `docs/framework/` | 当前架构事实、里程碑、原始历史归档 |

产品链路保持 Studio → REST → Service → NDJSON → AppHost → Runner → Process Plugin。
合仓不改变 AppHost、REST、Stable ABI 或 Worker 协议，不引入前端访问私有 C++ 实现。
原有 Core 开发指引仍在 `docs/agents/`。Plugin-Bellhop 和算法仓不迁入产品主仓。

## 历史与资源

五个源仓的全部 main 历史以不压缩的合并保留；原提交可在新仓直接查找。
`archive/{core,service,studio,distribution,docs}/main` 固定迁移前各仓入口。
精确 SHA、原文件树和目标目录见 `docs/migration/sources.json`（相对产品根）。
导入时所有子树与源仓完全相同；随后单独提交路径、CI、文档与锁格式适配。
五个源仓均无 Issue、PR、Release、tag 或 Wiki；旧 Actions 历史继续由归档仓提供。

## 契约与发行锁

- Service 是 OpenAPI 权威源，Studio 保留经校验的消费快照；根脚本
  `scripts/sync_openapi.py` 同步生成文件与摘要。
- Studio 锁升级至 `openocean.studio.openapi_lock.v2`，指向同仓 schema。
- Distribution 锁升级至 `openocean.distribution.lock.v2`。内部组件通过相对目录和
  版本声明绑定同一次 checkout，发行时解析同一个 HEAD 并写入 release manifest。
- 外部插件保留精确 commit 和 Git tree ID，不再依赖会随 autocrlf 改变的 tar 摘要。
- `scripts/distribution_lock.py` 默认校验内部配置；只有显式提供锁定的插件 checkout
  并使用 `--require-external --resolve` 才能产生发行来源事实。配置通过不等于发行通过。
- 旧产品锁仍在 `docs/migration/distribution-lock-before.json`，仅供追溯。

## 构建与 CI

根 `CMakePresets.json` 是唯一原生配置入口，使用调用环境的工具链；个人路径放入
`CMakeUserPresets.json`。前端在 `studio/` 内用 npm 独立构建。
复制式 SDK 目前限定 MinGW，通过 `OPENOCEAN_BUILD_SDK_BUNDLE` 显式控制；Linux Core
无需执行 Windows DLL 打包。此边界不代表 Linux 运行时已生产认证。

GitHub Actions 在根 `.github/workflows/` 管理：Studio 路径门禁、产品契约门禁、
Windows 原生及 Service 集成门禁。迁移完成后删除了不再执行的原组件 workflow 文本副本，
避免它们被误认为第二套运行入口；原提交仍可通过合并历史和 archive 分支追溯。

## 未完成项

迁移保留外部 Bellhop 插件 `3fb89a2` 的旧产品组合；新插件 `b187738` 的 package/node
身份切换没有被本轮迁移隐式启用。模型 pin `7e2b8a0` 在审计时无法取回，需插件线修复。
先前审计中的 Runtime/Service 测试失败、节点模板字段丢失、职责集中、架构检查范围、
覆盖率、sanitizer、MSVC 和长时 soak 问题继续存在。合仓不等于 Production Closed。

发布及归档状态和本轮实际测试记录见根 `docs/migration/README.md`。
