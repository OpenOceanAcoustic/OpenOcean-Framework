# OpenOcean Framework

OpenOcean Blueprint Simulation Platform 的产品主仓，包含 C++ Core/SDK、FastAPI Service、React Studio、发行工具和架构文档。当前为 `0.0.2-alpha.1` 内部评估版本；验证状态见 [CONTEXT](CONTEXT.md)。

```text
Studio -> REST/OpenAPI -> Service -> NDJSON AppHost -> Engine/Runner -> Process Plugin
```

## 项目结构

| 目录 | 职责 |
| --- | --- |
| `cpp/`、根 CMake、`cmake/` | 通用图、编译、执行、Snapshot、SDK 与原生工具 |
| `service/` | FastAPI 适配与 AppHost 生命周期 |
| `studio/` | 独立构建的蓝图前端 |
| `distribution/` | 产品锁、Windows 发行及真实 E2E |
| `docs/framework/` | 架构、里程碑、验收与历史归档 |
| `docs/migration/` | 五仓迁移来源、提交历史与验收记录 |

[Plugin-Bellhop](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Plugin-Bellhop) 和算法仓继续独立，通过导出 SDK 接入。Core 不定义领域物理 payload。

[Domain-Marine](https://github.com/OpenOceanAcoustic/OpenOcean-Framework-Domain-Marine)
是独立的海洋领域公共类型库，首批提供海洋基础、环境和声场契约。Framework 的
[Python SDK](sdk/python/README.md) 与 C++ typed binding 从契约生成接口、参数表单和
对象端口；Field-Core/Bellhop/RAM 在受管 Python worker 内通过显式桥接使用这些类型。
实施和验证状态见[领域集成记录](docs/framework/当前/后M20开发日志/2026-09-14_DOMAIN_INTEGRATION.md)。

## 前端独立开发

需要 Node 22，无需先编译 C++。

```bash
cd studio
npm ci
npm run check:api
npm test
npm run build
npm run dev
```

运行真实后端时设置 `OPENOCEAN_API_TARGET=http://127.0.0.1:8765`。浏览器壳层测试为 `npm run test:e2e`，首次运行先 `npx playwright install chromium`。

## 原生开发

需要 CMake 3.24+、Ninja、C++20 编译器、yaml-cpp 和 libarchive。Windows 使用提供上述依赖的 MSYS2 UCRT64 环境；Linux 可安装对应发行版开发包。前端依赖不参与 CMake。

```bash
cmake --preset gcc-debug
cmake --build --preset gcc-debug
ctest --preset gcc-debug --output-on-failure
```

输出位于 `bin/gcc-debug/`。复制式 SDK 支持原生 Linux／Windows 构建，并检查平台、编译器和运行库身份。编译与打包不代表测试或生产认证通过；当前暂缓的门禁见 [CONTEXT](CONTEXT.md)。

## Service 与契约

需要 Python 3.12+。在产品根执行：

```bash
python -m venv .venv
# 激活 .venv 后执行
python -m pip install -e './service[test]'
python service/scripts/export_openapi.py --check
python scripts/distribution_lock.py
python -m unittest discover -s tests -p 'test_*.py'
```

启动 Service 前将 `OPENOCEAN_APP_HOST` 指向 `bin/gcc-debug/core/openocean_app_host`（Windows 加 `.exe`），将 `OPENOCEAN_PLUGIN_BUILDER` 指向 `bin/gcc-debug/builder/openocean_plugin_builder`，然后执行 `python -m openocean_service --port 8765`。

Service OpenAPI 变更后执行 `python scripts/sync_openapi.py`，在同一提交更新 Studio 类型和发行摘要。前端不直接调用 AppHost 或读取 Core 私有文件。

## 发行与迁移

发行入口见 [distribution/README.md](distribution/README.md)。内部组件使用同一产品提交，外部插件固定 commit；开发机路径不进入产品锁。

原 Core、Service、Studio、Distribution、Docs 的历史全部保留，并提供 `archive/<component>/main` 分支。原仓归档后继续提供历史 Actions 记录。详情见[迁移说明](docs/framework/当前/MONOREPO_MIGRATION.md)及[来源清单](docs/migration/sources.json)。

## 状态

当前仍为 Alpha。合仓不改变既有 ABI 或运行语义，也不代表覆盖率、sanitizer、MSVC、长时可靠性或许可证决策已完成。当前架构事实以 [AGENTS.md](AGENTS.md) 和 [docs/framework/当前/](docs/framework/当前/) 为准。
