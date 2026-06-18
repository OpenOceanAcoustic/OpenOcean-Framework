# Domain Docs

How engineering skills should consume OpenOcean domain documentation while working in the implementation repository.

## Layout

This repository uses a single-context implementation layout, but the primary domain and planning source lives in the companion documentation repository:

`E:\phD_sysu\Framework\OpenOcean-Framework-docs`

Before implementation work, read the latest relevant files under:

- `当前/里程碑状态/`
- `当前/智能体工作包/C++模块/`
- `执行计划/`
- `评审/`

Prefer the newest dated execution plan when plans conflict. If the code and docs disagree, call out the mismatch and make the smallest justified implementation change.

## Local domain files

If `CONTEXT.md`, `CONTEXT-MAP.md`, or `docs/adr/` are added to this repository later, read the relevant files before architecture, diagnosis, TDD, or refactor work. If they do not exist, proceed silently and rely on the companion docs repository.

## Vocabulary

Use the project vocabulary from the docs repository: C++ First, Core Datatypes, Schema, Plugin Manifest, Blueprint Graph, Pin Type System, Graph Compiler, ExecutionPlan, DAG Runtime, Cache, RunSnapshot, DomainRole, Capability, PhysicalAssumption, Source, Environment, PropagationProduct, Noise, Reverberation, Receiver, Signal Synthesis, Processing, Detection, and Inversion.
