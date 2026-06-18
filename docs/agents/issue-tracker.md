# Issue tracker: GitHub

Issues、PRD 和可执行任务默认进入 GitHub Issues for `OpenOceanAcoustic/OpenOcean-Framework-docs`。

当技能要求发布、读取、评论、打标签或关闭 issue 时，在文档仓库中使用 `gh` CLI，并从 `git remote -v` 推断仓库。

## 常用操作

- 创建：`gh issue create --title "..." --body "..."`
- 读取：`gh issue view <number> --comments`
- 列表：`gh issue list --state open --json number,title,body,labels,comments`
- 评论：`gh issue comment <number> --body "..."`
- 打标签：`gh issue edit <number> --add-label "..."`
- 关闭：`gh issue close <number> --comment "..."`

如果任务最终需要代码实现，issue 正文应同时链接实现仓库 `E:\phD_sysu\Framework\OpenOcean-Framework` 的相关模块路径。
