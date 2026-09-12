# PBE-03 Blueprint Project, Asset and Transaction Design

Date: 2026-07-12
Status: Implementation Verified; Coverage Pending

## Purpose

PBE-03 turns the existing in-memory `BlueprintDocument` and atomic
`GraphPatch` into durable project assets. It adds stable asset identity,
project indexing, persistent transactions, cross-restart Undo/Redo, autosave,
crash recovery and semantic diff without changing Runner or runtime semantics.

## Canonical Layout

```text
<project>/
  <name>.ooproject.json
  Assets/Blueprints/*.oobp.json
  .openocean/
    registry.json
    journal/*.ootxn.json
    checkpoints/*.json
    autosave/*.oobp.autosave
    trash/<asset-id>/
    project.lock
```

Project manifests, Blueprint assets and committed transaction records are
durable facts. `registry.json` is a rebuildable index. Paths are storage
locations; references use stable RFC 4122 UUID v4 `AssetId` values.

## Safety Semantics

- One process owns the project write lock. Other processes may open read-only.
- All paths are constrained below the canonical project root.
- JSON files use flushed temporary writes followed by atomic replacement.
- A transaction validates on copies, persists a prepared record, applies all
  changes, then commits. Partial state is never exposed to the Engine.
- Undo and Redo append inverse or forward transactions. Existing history is
  never rewritten, and it remains available after restart.
- Delete moves an asset into the project trash and writes a tombstone. It does
  not change the AssetId.
- Autosave never overwrites the canonical asset. Recovery requires an explicit
  caller decision.
- Autosave is evaluated after mutations using configurable time and transaction
  thresholds; failures remain visible through project status.
- Emptying trash persists a permanent purge set. Old journal entries remain
  auditable but cannot resurrect a purged AssetId through Undo or Restore.

## Delivery Slices

1. Project manifest, Blueprint asset envelope, registry, lock and safe store.
2. Durable transaction model, inverse commands, Undo/Redo and trash.
3. Journal hash chain, checkpoint, autosave and deterministic recovery.
4. Semantic diff and forward/reverse dependency index.
5. OpenOceanEngine, AppHost and FastAPI project contracts.

## Boundaries

PBE-03 does not add multiplayer editing, Git storage, Studio panels, scheduler
semantics, plugin protocol changes, or acoustic physical contracts. Large data
continues to use artifact/shared-memory descriptors.

## Exit Gate

- Patch, transaction, Undo and Redo are atomic.
- Restart reconstructs history and crash recovery creates no half-written asset.
- Rename and move preserve AssetId references.
- Journal sequence, digest and hash chain are verified before replay.
- Semantic diff detects graph, payload, mapping, parameter and dependency changes.
- PBE-03 new code reaches at least 95% line and 90% branch coverage.

The functional exit gates are verified. The final line/branch coverage item was
not executed in this continuation by explicit request and remains open.
