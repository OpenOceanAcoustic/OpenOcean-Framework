# 可连线的 Munk / Bellhop 2D 演示

状态：工作流实现、构建、实际 Runner 计算和前端演示完成；未提交。
新增回归只完成类型/语法检查，测试套件继续暂缓。本记录不作生产或数值认证。

## 功能修复

1. 原完整对象 Handle 没有端口局部定位祖先，多个输入会重叠。现在每个 port-label 独立定位，
   12px 可见连线点固定在标签两侧；契约字段和参数默认折叠，连线点留在外部。
   真实浏览器采集 Bellhop 五个输入分别位于不同 Y 坐标，12 节点/15 边可见。
2. Marine 新增 profiles 包（坐标系、采样轴、Munk、恒定物性、水文组装），复用原公共契约。
   来源/声源/接收节点仍来自 sources，计算仍为已有 Bellhop2D 包。没有修改 Field-Core/模型仓源码。
3. 首次运行发现 `RunPreparation::prepare_runtime` 填充 Process/Command 的固定参数，漏了 Python。
   `cpp/src/app/engine/prepare_executors.cpp` 增加同一不可变 payload 快照到 Python options 的传递。
   修改的是 Engine 组装边界，没有从 worker 回读编辑图，也没有增加新执行路径。
4. Engine 事件 API 按 `event.sequence > cursor` 读取；Studio 原先用 next_sequence 作为已消费游标，
   会跳过下一条事件。改为 next_sequence−1、单调推进、过滤已读项，并在生命周期变化时读取最后一页。
   该缺陷会让已完成节点仍显示运行中；相关 hook 回归已补写、未执行。

涉及 Environment/Source/Propagation/Receiver 配置与展示；公共单位、坐标、能力、包摘要规则、
物理语义与 Snapshot 输出未重定义。固定参数原有 configuration_digest 继续进入执行身份。

## 演示入口

- 前端 http://localhost:50002/ （局域网 http://192.168.3.139:50002/）。后端仅 127.0.0.1:8765。
- 项目目录：`build/demo-50002/workspace/projects/MunkBellhop2D`，资产 `Munk 剖面 · Bellhop 2D`。
- 原 MarineDemo 未改。新演示自己的会话和项目写句柄已释放，用户可重新打开。
- 原始生成配方/文档：`build/demo-50002/munk/`；兄弟领域库 `tools/emit_munk_workflow.py` 可重新生成。
- 源码和科学参数说明：`../OpenOcean-Framework-Domain-Marine/docs/MUNK_WORKFLOW.md`。

## 可追溯证据

- 原始失败 run：`munk-bellhop2d-demo-1`，缺参诊断保存于该 run 的 Snapshot。
- 修复后 run：`munk-bellhop2d-demo-2`，12 succeeded、0 failed/cancelled/cache-skip，40×99 网格。
- 浏览器实际按钮启动：`ui-manual-1789404213381`、`ui-manual-1789404378440` 均 completed。
  后一个已显示原生网格 canvas；截图脚本在后续调整面板后的局部截图阶段失败，不算整段脚本通过。
  模型成功以对应 Service/原生 Snapshot 为证，不用截图脚本退出码代替。
- `build/demo-50002/munk-workflow.png` 是真实工作流截图；`munk-result.png` 由真实已持久化结果生成。
- `munk-preview.json`、`munk-snapshot.json`、`munk-run.json` 保存读取到的实际结果，原始 Snapshot/报告/Trace
  保留在 demo workspace 下的 run 目录中。2558/3960 有效点；无效掩码不进行填充或物理解释。
- CMake AppHost 重编译链接通过；Studio `npm run build` 和新增测试 `tsc --noEmit` 通过；Python compileall 通过。
- 字符串边界扫描：Framework 552 文件、Domain 24 文件，652 候选全部登记，零违规。
- 新增 Munk 公式/采样预算/单位与坐标拒绝、Engine 整图参数传递、端口折叠保留、事件游标回归；均未运行。

仍需数值收敛和参考值比对；一次演示不关闭现有基础设施、长测和双平台缺口。


## 230 Hz / 301×501 更新

- 同一 230 Hz 项目接收网格更新为 301 深度点（0–5000 m）×501 距离点（0–50 km，100 m 步长）；发射角 −80°..80°、声源深度 1000 m、301 束、积分步长 20 m 保持。
- 第一次小网格运行 Bellhop 成功，但旧展示节点拒绝超过 65,536 点；展示契约、Runtime Snapshot 与 Studio 现统一采用有限上限 262,144 点。JSON 通用字节/节点预算未放宽，Artifact 大数组链路仍是待修缺口。
- 新私有展示契约 `oo.marine.presentation.DenseScalarGridPreview@1.0.0`，包 `marine-presentation@0.1.0-alpha.3`；新插件 `openocean.marine.presentation@0.1.0-alpha.3`。旧安装包保持不可变，原 100 Hz 示例仍锁定旧插件。
- 初次尝试同 schema ID 的新 minor 版本时，运行激活仍命中了旧尺寸约束；最终采用独立私有 schema ID。版本选择问题尚未修复，不作为兼容认证。
- 可复现打包：`python3 ../OpenOcean-Framework-Domain-Marine/tools/build_packages.py --framework ../OpenOcean-Framework --generated build/native314/generated --only presentation --version 0.1.0-alpha.3 --output build/presentation-alpha3`，随后使用 Framework plugin_builder build/install。
- 真实 Studio 按钮运行 `ui-manual-1789449923770` completed，12 succeeded、零失败/缓存跳过；Snapshot 与前端 canvas 均成功。结果 150,801 点，149,783 点有效，1,018 点无效，保留掩码。
- Framework 证据目录 `build/demo-50002/munk-230hz/`：`browser301x501.json`、`preview301x501.json`、`result301x501.png`；先前失败运行记录保留。
- AppHost 编译链接、Studio build/typecheck、Python compileall、结构化接口静态门禁通过；新增 C++/Python/TS 尺寸与掩码回归未执行，C++ 测试目标未编译。真实单案例演示不等同自动 E2E 套件或生产认证。


## 常用物理量编辑（保留原卡片样式）

- 撤回仅为简化外观所做的配色、边框、阴影、状态和信息展示改动。功能改为常用物理量 + 折叠高级字段，不改变公共数据端口或执行语义。
- 声源：频率、深度；接收采样：最大距离（km）、距离点数、最大深度（m）、深度点数；Bellhop：发射角范围；Munk：轴线声速、声道轴深度；边界：海面/海底深度及海底纵波声速。
- 海洋预设由 Domain `plugins/munk-card-controls.json` 拥有。Framework 仅解释数值、明确单位比例、等距数组控件和结构化字段路径，不根据插件名称推断物理语义。模板导出器同时生成 `workbench-card-profiles.json`。
- 部署用 `VITE_OPENOCEAN_CARD_PROFILES=/workbench-card-profiles.json`，当前本地 catalog 复制在 Studio public/ 下并被 git 忽略。蓝图 `NodeMetadata.ui` 现为字符串字典，只记录 `card_profile` 身份；不把 JSON 对象转成嵌套字符串。缺少预设时保留高级编辑并报告原因。
- 控件只能绑定已安装插件声明的参数。修改嵌套值时复制并提交已声明的父字段，保留其他对象成员；多源/多频率不默默编辑第一项，非等距采样不自动转成等距网格。此批精简预设覆盖 Munk 示例，未声称所有插件都已有领域交互设计。
- 真实浏览器进行了 230→231→230 Hz、50→51→50 km、501→503→501 距离点数的编辑往返，原始 payload 完整一致、后端图校验通过。证据 `build/demo-50002/munk-230hz/common-settings-edit.json`。已保存项目并更新可下载蓝图。
- Studio build/typecheck、Python py_compile、结构化接口静态门禁通过。新增 `cardParameters.test.ts` 和 `CommonParameters.test.tsx` 回归未执行，未重跑求解器或自动 E2E 套件。
- 实施时向旧 `NodeMetadata.ui` 提交对象曾导致 502 和 AppHost 状态重建；最终使用已有字符串身份接口，未修改 Core。错误类型入口的结构化拒绝/故障诊断仍需基础设施审计，不视为已修复。
