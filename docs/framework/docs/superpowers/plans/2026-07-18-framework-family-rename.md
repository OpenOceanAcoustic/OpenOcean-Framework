# OpenOcean Framework Family Rename Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Rename the five OpenOcean infrastructure repositories to the canonical `OpenOcean-Framework-*` family without changing runtime contracts or rewriting Git history.

**Architecture:** Perform a source-coordinate migration first while all old checkout paths remain valid, commit each repository independently, then rename local directories and repair the Core linked worktree. Recompute Distribution component commits and source archive digests after all source edits, and validate the final lock using the canonical sibling paths.

**Tech Stack:** Git worktrees, CMake/CTest, Python/pytest, Node.js/npm/Vitest, PowerShell, GitHub CLI, JSON component locks.

## Global Constraints

- Canonical repositories are `OpenOcean-Framework-Core`, `OpenOcean-Framework-Service`, `OpenOcean-Framework-Studio`, `OpenOcean-Framework-Distribution`, and `OpenOcean-Framework-Docs`.
- `OpenOcean-OOB-Plugin` remains external and unchanged.
- Product, C++ namespace, executable names, Stable ABI, worker protocol, AppHost contract, REST contract, PackageSpec, plugin IDs and schema IDs must not be renamed.
- Current source and current-fact docs use no compatibility aliases.
- Framework history must not be rewritten.
- Remote non-fast-forward rejection must stop the operation; no automatic pull, merge or rebase.
- Existing untracked build, artifact, node_modules and worktree-local files must not be committed.

---

### Task 1: Core Repository Coordinates

**Files:**
- Modify: `OpenOcean-Framework-Core/README.md`
- Modify: `OpenOcean-Framework-Core/docs/agents/issue-tracker.md`
- Modify: `OpenOcean-Framework-Core/AGENTS.md`
- Modify: `OpenOcean-Framework-Core/docs/agents/domain.md`
- Modify: `OpenOcean-Framework-Core/examples/python_worker/python_worker_spec.template.json`

**Interfaces:**
- Consumes: canonical repository map from the approved design.
- Produces: Core source that points only to canonical infrastructure repositories and portable example paths.

- [ ] **Step 1: Replace current repository navigation coordinates**

Use `OpenOceanAcoustic/OpenOcean-Framework-Core`, `-Service`, `-Studio`, `-Distribution`, and `-Docs`. Keep `OpenOceanAcoustic/OpenOcean-OOB-Plugin` unchanged.

- [ ] **Step 2: Remove machine-specific previous Core paths from the Python worker template**

Use `${OPENOCEAN_FRAMEWORK_CORE_ROOT}` placeholders so the example no longer embeds `E:/phD_sysu/Framework/OpenOcean-Framework`.

- [ ] **Step 3: Verify and commit**

```powershell
git diff --check
cmake --build --preset gcc-debug -j 4
ctest --preset gcc-debug --output-on-failure
git add README.md AGENTS.md docs/agents examples/python_worker/python_worker_spec.template.json
git commit -m "Series rename: identify Framework Core repository"
```

Expected: build succeeds and CTest reports `97/97` passed.

### Task 2: Service Repository Coordinates

**Files:**
- Modify: `OpenOcean-Framework-Service/README.md`
- Modify: `OpenOcean-Framework-Service/.github/workflows/quality.yml`
- Modify: `OpenOcean-Framework-Service/tests/test_current_facts_docs.py`

**Interfaces:**
- Consumes: `OpenOcean-Framework-Core` release bundle and `OpenOcean-Framework-Docs` sibling path.
- Produces: Service CI and docs tests independent of previous repository names.

- [ ] **Step 1: Update README and CI coordinates**

Change the Framework release download repository to `OpenOceanAcoustic/OpenOcean-Framework-Core` and all family navigation links to canonical names.

- [ ] **Step 2: Update docs sibling lookup**

Set the documentation sibling directory to `OpenOcean-Framework-Docs`.

- [ ] **Step 3: Verify and commit**

```powershell
python -m pytest tests -q
python scripts/export_openapi.py --check
git diff --check
git add README.md .github/workflows/quality.yml tests/test_current_facts_docs.py
git commit -m "Series rename: identify Framework Service repository"
```

Expected: Service tests pass and the checked OpenAPI artifact remains byte-identical.

### Task 3: Studio Repository Coordinates

**Files:**
- Modify: `OpenOcean-Framework-Studio/README.md`
- Modify: `OpenOcean-Framework-Studio/contracts/openapi.lock.json`

**Interfaces:**
- Consumes: REST contract from `OpenOceanAcoustic/OpenOcean-Framework-Service`.
- Produces: generated TypeScript client lock bound to the renamed Service repository.

- [ ] **Step 1: Update navigation and OpenAPI repository coordinate**

Change `service_repository` to `OpenOceanAcoustic/OpenOcean-Framework-Service`. Do not alter the Service commit, REST contract or OpenAPI SHA256.

- [ ] **Step 2: Verify and commit**

```powershell
npm run check:api
npm run test -- --run
npm run build
git diff --check
git add README.md contracts/openapi.lock.json
git commit -m "Series rename: identify Framework Studio repository"
```

Expected: generated API has no diff, Vitest passes and production build succeeds.

### Task 4: Distribution Defaults And Repository Lock

**Files:**
- Modify: `OpenOcean-Framework-Distribution/README.md`
- Modify: `OpenOcean-Framework-Distribution/openocean-distribution.lock.json`
- Modify: `OpenOcean-Framework-Distribution/tests/test_distribution_lock.ps1`
- Modify: `OpenOcean-Framework-Distribution/scripts/stage_v0_0_1.ps1`
- Modify: `OpenOcean-Framework-Distribution/scripts/build_release_service.ps1`
- Modify: `OpenOcean-Framework-Distribution/scripts/certify_v0_0_1_plugins.ps1`

**Interfaces:**
- Consumes: exact final commits and source archive SHA256 values from Core, Service, Studio and OOB.
- Produces: `openocean.distribution.lock.v1` with canonical GitHub coordinates and canonical sibling defaults.

- [ ] **Step 1: Update default sibling directories and README navigation**

Use `OpenOcean-Framework-Core`, `OpenOcean-Framework-Service`, `OpenOcean-Framework-Studio`, and `OpenOcean-Framework-Distribution`. Keep `OpenOcean-OOB-Plugin` unchanged.

- [ ] **Step 2: Recompute source archive digests**

For each locked component, run `git archive --format=tar HEAD`, calculate SHA256 and update its commit/digest pair. Repository coordinates become:

```text
OpenOceanAcoustic/OpenOcean-Framework-Core
OpenOceanAcoustic/OpenOcean-Framework-Service
OpenOceanAcoustic/OpenOcean-Framework-Studio
OpenOceanAcoustic/OpenOcean-OOB-Plugin
```

- [ ] **Step 3: Verify the lock with explicit paths and commit**

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tests/test_distribution_lock.ps1
git diff --check
git add README.md openocean-distribution.lock.json tests scripts
git commit -m "Series rename: identify Framework Distribution repository"
```

Expected: lock verifies all four exact commits, versions, source archive digests and the Service OpenAPI digest.

### Task 5: Docs And Reference Plugin Navigation

**Files:**
- Modify: `OpenOcean-Framework-Docs/README.md`
- Modify: `OpenOcean-Framework-Docs/当前/OPENOCEAN_SERIES_REPOSITORIES.md`
- Modify: `OpenOcean-Framework-Docs/当前/CODE_FACT_BASELINE.md`
- Modify: `OpenOcean-Framework-Docs/当前/POST_M20_DEVELOPMENT_CHANGELOG.md`
- Modify: current PBE-09 repository split/rename records and current audit HTML links.
- Modify: `OpenOcean-OOB-Plugin/README.md`

**Interfaces:**
- Consumes: final canonical repository coordinates and commit facts.
- Produces: one current documentation vocabulary; historical archives remain unchanged.

- [ ] **Step 1: Update current docs and HTML evidence links**

Replace current infrastructure coordinates with canonical names. Where the old names are needed to explain migration history, label them `previous name`.

- [ ] **Step 2: Update OOB series navigation**

Point to the five canonical infrastructure repositories while retaining the sentence that OOB is an external Reference Domain Plugin.

- [ ] **Step 3: Scan and commit each repository**

```powershell
rg "OpenOcean-(Framework|Service|Studio|Distribution|Framework-docs)" 当前 README.md 网页
git diff --check
git commit -m "docs: adopt Framework family repository names"
```

Expected: any remaining old name in current docs is explicitly historical.

### Task 6: Local Checkout Rename And Worktree Repair

**Files:**
- Move local checkout directories under `E:/phD_sysu/Framework`.
- Repair Git worktree administration for Core.

**Interfaces:**
- Consumes: clean committed repositories under previous directory names.
- Produces: canonical local sibling layout.

- [ ] **Step 1: Rename standalone repositories**

Use native PowerShell `Move-Item -LiteralPath` after confirming every source and destination absolute path. Rename Service, Studio, Distribution and Docs.

- [ ] **Step 2: Rename Core common repository and linked worktree**

Move `OpenOcean-Framework` to `OpenOcean-Framework-Core`, move the linked worktree to `.codex-worktrees/OpenOcean-Framework-Core-pbe1`, then run:

```powershell
git -C E:/phD_sysu/Framework/OpenOcean-Framework-Core worktree repair `
  E:/phD_sysu/Framework/.codex-worktrees/OpenOcean-Framework-Core-pbe1
```

Do not edit `.git/worktrees/*` manually.

- [ ] **Step 3: Verify repository identity**

Run `git status`, `git rev-parse --show-toplevel`, `git worktree list` and `git remote -v` from every canonical checkout.

Expected: all repositories open normally and no previous current checkout directory remains.

### Task 7: Final Cross-Repository Verification

**Files:**
- No source changes unless a gate finds a rename defect.

**Interfaces:**
- Consumes: canonical sibling layout and final Distribution lock.
- Produces: auditable local rename closure.

- [ ] **Step 1: Run local gates**

```powershell
cmake --build --preset gcc-debug -j 4
ctest --preset gcc-debug --output-on-failure
python -m pytest tests -q
npm run check:api
npm run test -- --run
npm run build
npm --prefix OpenOcean-Framework-Distribution ci
```

- [ ] **Step 2: Run lock and naming scans**

Verify the final Distribution lock using canonical sibling paths. Scan current source and current docs for unlabeled old repository coordinates. Run `git diff --check` in every repository.

- [ ] **Step 3: Record closure**

Append final commit IDs, local path verification and GitHub publication status to the rename design log and commit Docs.

### Task 8: GitHub Rename And Publication

**Files:**
- Git remote configuration only.

**Interfaces:**
- Consumes: authenticated `gh`, canonical local repositories and final commits.
- Produces: canonical GitHub repositories and remotes.

- [ ] **Step 1: Check authentication**

```powershell
D:/MSYS2/ucrt64/bin/gh.exe auth status
```

If authentication is absent, record remote publication as blocked and stop this task without changing remote history.

- [ ] **Step 2: Rename/create repositories**

Rename existing Core and Docs repositories. Create Service, Studio and Distribution as Private repositories with default branch `main`.

- [ ] **Step 3: Set remotes and push**

Push only the intended Core branch/tag and each new repository `main`. Stop on any non-fast-forward rejection.
