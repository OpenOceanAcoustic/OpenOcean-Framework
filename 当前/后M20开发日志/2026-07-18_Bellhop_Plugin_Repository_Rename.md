# Bellhop Plugin Repository Rename

日期：2026-07-18

状态：本地实现与跨仓锁验证完成；GitHub 远端发布待认证。

## 决策

参考领域插件仓库从：

```text
OpenOcean-OOB-Plugin
```

硬切换为：

```text
OpenOcean-Framework-Plugin-Bellhop
```

`OpenOcean-Bellhop` 继续是独立算法仓库。新插件仓只负责 SDK binding、进程 Worker、APKG、SHD Writer 和跨仓产品验收，不把 Bellhop/OOB/SHD 语义引入 Framework Core。

## 不变量

本次只修改仓库、BOM 和本地 checkout 身份。以下运行契约不变：

- `openocean.demo.oob` 与 `openocean.demo.oob_shd_writer`；
- payload/schema/interface ID；
- Stable ABI、worker protocol 和 PackageSpec；
- `oob_compute.apkg` 与 `oob_shd_writer.apkg` 文件名。

## 提交与锁定事实

| 组件 | 提交 | 事实 |
| --- | --- | --- |
| Core | `e4ffa85` | 更新参考插件仓库链接 |
| Studio | `6623b35` | 更新真实 E2E 默认插件目录 |
| Bellhop Plugin | `3fb89a2` | 更新仓库标题与职责说明 |
| Distribution | `5a61db2` | `bellhop_reference_plugin`、`BellhopPluginRoot`、CI 与锁摘要 |

Distribution lock 已验证 4 个组件，Bellhop 插件源码归档摘要为：

```text
821e33be48b2cacbbf10c8d12985dadffc5ed78de40979bd72a0ac496c776eae
```

Studio 在新默认路径下通过固定 OpenAPI 检查、55/55 Vitest 与 production build。Distribution 的直接锁验证和 `npm run test:lock` 均通过，返回组件键 `bellhop_reference_plugin`。

## 本地路径

当前独立 Git checkout：

```text
E:\phD_sysu\Framework\OpenOcean-Framework-Plugin-Bellhop
```

旧 sibling 路径不再存在。插件仓原有未跟踪 build 目录随仓库整体移动，未删除、未提交。

## 待完成

- `gh auth login` 后创建 `OpenOceanAcoustic/OpenOcean-Framework-Plugin-Bellhop`。
- 将本地 remote 绑定到新仓并推送 `main`。
- 从新远端 fresh clone 后重跑 Distribution lock 和便携发行门禁。
