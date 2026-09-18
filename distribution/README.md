# OpenOcean Distribution

本目录是 `OpenOcean-Framework` 内的发行模块。产品版本仍由 `distribution/VERSION` 管理，Core、Service、Studio 各自保留组件版本及稳定协议。

## 锁检查

在仓库根执行 `python scripts/distribution_lock.py`，校验内部组件路径、版本、协议与 OpenAPI 同步关系。此命令不会声称已验证外部插件。

完整发行来源检查需要独立且干净的插件 checkout：

```powershell
python scripts/distribution_lock.py --plugin-root <locked-plugin-checkout> --require-external --resolve
```

内部组件必须来自同一干净主仓 HEAD；外部插件必须匹配 `openocean-distribution.lock.json` 的 commit/tree。Git tree 标识不受 autocrlf 影响。原拆仓锁留在 `../docs/migration/distribution-lock-before.json`。

## Windows 发行

在具备 MinGW、Python 及 Node 的环境中，先分别安装 `studio/` 与本目录的 npm 依赖，并安装 `service[test,build]`。脚本默认定位同仓 Core、Service、Studio。

```powershell
./distribution/scripts/certify_v0_0_1_plugins.ps1 -BellhopPluginRoot <locked-plugin-checkout>
./distribution/scripts/stage_v0_0_1.ps1 -BellhopPluginRoot <locked-plugin-checkout>
./distribution/scripts/certify_v0_0_1_portable.ps1
```

当前产品锁固定 Bellhop 0.2.0 及独立 Field-RayMode 模型的精确提交和 Git tree。认证脚本从锁定模型源码构建 SDK worker，发行包使用 `bellhop_compute.apkg` 和 `bellhop_shd_writer.apkg`。脚本文件名保留历史兼容入口；这不表示 Windows 生产验收已通过。不得用最新分支替代精确锁。

真实浏览器 E2E 的编排位于 `e2e/support/run-real-e2e.mjs`，使用同仓 Service/Studio 和显式指定的 AppHost、插件制品。Studio 的 `test:e2e:real` 是此入口的便利调用。旧组件 workflow 已迁至根 `.github/workflows/`。

产物写入忽略的 `distribution/artifacts/`，不提交 SDK、ZIP、仿真结果或运行缓存。生产认证状态见 `../docs/framework/当前/MONOREPO_MIGRATION.md`。


Linux 真实 RayMode 浏览器开发验证（使用单独构建的、与锁匹配的 APKG）：

```sh
OPENOCEAN_E2E_FIXTURE=raymode \
OPENOCEAN_RAYMODE_PLUGIN_DIST=/absolute/path/to/plugin/dist \
OPENOCEAN_E2E_PYTHON=/absolute/path/to/service/python \
node distribution/e2e/support/run-real-e2e.mjs
```

此流程启动真实 AppHost、FastAPI 和 Studio；旧 OOB 用例仍作为旧插件历史兼容流程保留。
Linux 干净产品包及双平台生产认证仍需独立完成。
