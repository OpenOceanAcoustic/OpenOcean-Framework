# Bellhop Plugin Repository Rename Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Rename the external reference plugin repository from `OpenOcean-OOB-Plugin` to `OpenOcean-Framework-Plugin-Bellhop` without changing runtime plugin, schema, Stable ABI, worker protocol or PackageSpec identifiers.

**Architecture:** The repository name describes the source and release boundary; runtime identities remain package-owned compatibility contracts. Distribution changes its BOM role key from `oob_reference_plugin` to `bellhop_reference_plugin`, recalculates the locked source commit and archive digest, and consumes the renamed sibling checkout.

**Tech Stack:** Git, PowerShell, JSON, CMake, Node.js/Vitest, OpenOcean Distribution lock.

## Global Constraints

- Do not rename `openocean.demo.oob`, `openocean.demo.oob_shd_writer`, schema IDs, interface hashes or `.apkg` filenames.
- Do not modify `OpenOcean-Bellhop`; it remains the separate algorithm repository.
- Do not delete local build, `dist/`, `artifacts/` or other untracked outputs.
- Do not create or push GitHub repositories until `gh auth login` succeeds.
- Use `OpenOcean-Framework-Plugin-Bellhop` as the only current repository and sibling directory name.

---

### Task 1: Rename repository identity in the Core, Studio and plugin repositories

**Files:**
- Modify: `OpenOcean-Framework-Core/README.md`
- Modify: `OpenOcean-Framework-Studio/e2e/support/run-real-e2e.mjs`
- Modify: `OpenOcean-Framework-Plugin-Bellhop/README.md`

- [x] Replace repository links and default local paths with `OpenOcean-Framework-Plugin-Bellhop`.
- [x] Keep all runtime IDs and APKG filenames unchanged.
- [x] Run repository-specific formatting and targeted tests.
- [x] Commit each repository independently.

### Task 2: Migrate Distribution BOM identity

**Files:**
- Modify: `OpenOcean-Framework-Distribution/openocean-distribution.lock.json`
- Modify: `OpenOcean-Framework-Distribution/scripts/Test-DistributionLock.ps1`
- Modify: `OpenOcean-Framework-Distribution/scripts/stage_v0_0_1.ps1`
- Modify: `OpenOcean-Framework-Distribution/scripts/certify_v0_0_1_plugins.ps1`
- Modify: `OpenOcean-Framework-Distribution/tests/test_distribution_lock.ps1`
- Modify: `OpenOcean-Framework-Distribution/.github/workflows/quality.yml`
- Modify: `OpenOcean-Framework-Distribution/README.md`

- [x] Rename `OobPluginRoot` to `BellhopPluginRoot` and `oob_reference_plugin` to `bellhop_reference_plugin`.
- [x] Change the repository coordinate and default sibling directory.
- [x] Lock the new Core/Studio/plugin commits and recalculate source archive SHA256 values.
- [x] Run `Test-DistributionLock.ps1` against all renamed local checkouts.
- [x] Commit the Distribution changes.

### Task 3: Rename the local checkout and current documentation

**Files:**
- Move: `OpenOcean-OOB-Plugin` to `OpenOcean-Framework-Plugin-Bellhop`
- Modify: `OpenOcean-Framework-Docs/README.md`
- Modify: `OpenOcean-Framework-Docs/当前/OPENOCEAN_SERIES_REPOSITORIES.md`
- Modify: current operational PBE/OOB documents that provide executable paths
- Create: `OpenOcean-Framework-Docs/当前/后M20开发日志/2026-07-18_Bellhop_Plugin_Repository_Rename.md`

- [x] Move the checkout with its `.git` and untracked outputs intact.
- [x] Update current navigation and executable path references.
- [x] Preserve dated historical statements only when explicitly marked as superseded evidence.
- [x] Verify the seven top-level Git roots and commit the docs changes.

### Task 4: Final verification

- [x] Run Studio API lock and test/build gates affected by the default path change.
- [x] Run the Distribution lock gate with `BellhopPluginRoot`.
- [x] Scan non-archived current sources for stale `OpenOcean-OOB-Plugin`, `OobPluginRoot` and `oob_reference_plugin` references.
- [x] Run `git diff --check` in every changed repository.
- [x] Record GitHub authentication and remote migration as pending when `gh auth status` is not authenticated.
