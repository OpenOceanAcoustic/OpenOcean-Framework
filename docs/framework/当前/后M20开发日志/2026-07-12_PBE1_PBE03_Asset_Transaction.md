# PBE-03 Asset and Transaction Gate

Date: 2026-07-12
Status: Implementation Verified; Coverage Pending

## Baseline

The code baseline already provides `BlueprintDocument` v1, semantic digest,
revisioned atomic `GraphPatch`, cache identity and strict Runner compilation.
No project/asset/transaction/journal subsystem exists at the start of PBE-03.

## Implemented Scope

- Add the project manifest, stable AssetId and rebuildable AssetRegistry.
- Add persistent transactions and cross-restart Undo/Redo.
- Add bounded autosave, checkpoints and deterministic crash recovery.
- Add project trash, dependency-safe rename/delete and semantic diff.
- Expose the same contract through OpenOceanEngine, AppHost and FastAPI.
- Add configurable transaction/time based autosave evaluation and expose its
  health through project status.
- Make empty-trash explicit and irreversible while retaining the journal as an
  audit chain.
- Extend semantic diff to asset display names, paths and dependency references.

## Fixed Decisions

- Persistent complete transaction history.
- Single writer with read-only secondary opens.
- Asset deletion uses the project trash.
- Windows is the primary durability platform.
- Python and UI never parse or mutate journal files directly.

## Evidence

- `cmake --build --preset gcc-debug`: passed.
- `ctest --preset gcc-debug --output-on-failure`: 87/87 passed.
- `python -m pytest py/tests -q`: 21 passed, 1 skipped.
- `npm --prefix ui run build`: passed; Vite reports a non-blocking chunk-size warning.
- Project tests cover stable UUID identity, registry rebuild and locking,
  transaction atomicity, cross-restart Undo/Redo, prepared-journal rollback,
  hash-chain tamper rejection, autosave/recovery, trash/restore/purge, dependency
  safety, semantic diff and Engine/AppHost/FastAPI integration.

LCOV and branch coverage were intentionally not run in this continuation. The
phase remains `Implementing` in the umbrella ledger until those numerical gates
are measured.
