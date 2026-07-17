# Issue tracker: GitHub

Issues and PRDs for this repository live in GitHub Issues for `OpenOceanAcoustic/OpenOcean-Framework-Core`.

Use the `gh` CLI from inside the implementation repository when a skill says to publish, fetch, label, comment on, or close an issue. Infer the repository from `git remote -v`.

## Common operations

- Create: `gh issue create --title "..." --body "..."`
- Read: `gh issue view <number> --comments`
- List: `gh issue list --state open --json number,title,body,labels,comments`
- Comment: `gh issue comment <number> --body "..."`
- Label: `gh issue edit <number> --add-label "..."`
- Close: `gh issue close <number> --comment "..."`

When an implementation issue depends on planning details, link the relevant file in `E:\phD_sysu\Framework\OpenOcean-Framework-Docs`.
