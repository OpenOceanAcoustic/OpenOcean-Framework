# OpenOcean Framework Family Rename Design

Date: 2026-07-18

Status: Locally Implemented; amended by the Bellhop plugin repository rename on 2026-07-18

## 1. Objective

Before the first `v0.0.1` release, perform one hard repository-family rename so that every infrastructure repository clearly belongs to the same product family:

```text
OpenOcean-Framework-Core
OpenOcean-Framework-Service
OpenOcean-Framework-Studio
OpenOcean-Framework-Distribution
OpenOcean-Framework-Docs
```

The external reference plugin is named `OpenOcean-Framework-Plugin-Bellhop`. It consumes the exported SDK; the shared `OpenOcean-Framework-` prefix identifies the product family but does not move Bellhop or SHD semantics into Core.

## 2. Canonical Rename Map

| Previous repository | Canonical repository |
| --- | --- |
| `OpenOcean-Framework` | `OpenOcean-Framework-Core` |
| `OpenOcean-Service` | `OpenOcean-Framework-Service` |
| `OpenOcean-Studio` | `OpenOcean-Framework-Studio` |
| `OpenOcean-Distribution` | `OpenOcean-Framework-Distribution` |
| `OpenOcean-Framework-docs` | `OpenOcean-Framework-Docs` |
| `OpenOcean-OOB-Plugin` | `OpenOcean-Framework-Plugin-Bellhop` |

The same mapping applies to current local checkout directory names and GitHub repository URLs.

## 3. Invariants

The rename changes repository identity, navigation and default checkout paths. It does not rename runtime or wire contracts:

- Product name remains `OpenOcean`.
- C++ namespace remains `openocean`.
- CMake targets and executable names remain unchanged.
- `openocean.app_host.control.v1`, `openocean.service.rest.v1`, Stable ABI, worker protocol and PackageSpec identifiers remain unchanged.
- Distribution lock component keys are `framework`, `service`, `studio` and `bellhop_reference_plugin`.
- Plugin IDs, schema IDs, interface hashes and APKG digests are not changed merely because repositories are renamed.
- Framework Git history is not rewritten.

## 4. Hard-Cut Policy

No compatibility aliases are kept in current source, CI or current-fact documentation. After migration:

- current README navigation uses only canonical names;
- CI checkout and release download coordinates use only canonical names;
- script default sibling directories use only canonical names;
- Distribution lock uses only canonical GitHub coordinates;
- current docs and audit facts use only canonical names.

Archived historical documents may retain old names as historical evidence. When an old name appears in a current migration record, it must be explicitly labeled as a previous name.

## 5. Safe Migration Order

1. Commit this design in the existing Docs repository.
2. Update source-controlled references in Core, Service, Studio, Distribution, Docs and OOB while their current checkout paths still work.
3. Run repository-local tests and Distribution lock validation using explicit paths.
4. Commit each repository independently.
5. Rename standalone local checkout directories.
6. Rename the Core common Git directory and its linked worktree, then run `git worktree repair`; do not hand-edit worktree administration files.
7. Re-run fresh-path and cross-repository gates under the canonical directory names.
8. After `gh auth login`, rename existing GitHub Core and Docs repositories, create the new Private Service, Studio and Distribution repositories, update remotes and push `main` or the existing Core branch.
9. If any remote rejects a non-fast-forward update, stop without pull, merge or rebase.

## 6. Required Source Updates

### Core

- README repository navigation and issue-tracker coordinates.
- Docs checkout path in agent guidance.
- Developer examples that embed the previous Core checkout path.
- Existing remote URL after GitHub rename.

### Service

- README navigation.
- Framework release-download repository in CI.
- Docs sibling path used by documentation tests.

### Studio

- README navigation.
- OpenAPI lock `service_repository` coordinate.
- Bellhop reference plugin paths use the canonical `OpenOcean-Framework-Plugin-Bellhop` sibling directory.

### Distribution

- README navigation.
- All component repository coordinates in `openocean-distribution.lock.json`.
- Default sibling checkout paths in scripts and lock tests.
- Private CI checkout coordinates are read from the updated lock.

Repository renaming alone does not change source archive SHA256 values because Git archive contents remain unchanged. Any content update made for this migration creates a new commit and therefore requires recomputing the affected component commit and source archive digest in the Distribution lock.

### Docs And Bellhop Plugin

- Current series navigation and current-fact documents use canonical names.
- Current audit HTML links target the new sibling directories.
- Bellhop plugin README points to the renamed family repositories while retaining its external SDK-consumer identity.

## 7. Verification Gates

Repository gates:

```text
Core:         Debug build and 97 CTest tests
Service:      pytest and deterministic OpenAPI export
Studio:       OpenAPI lock check, Vitest and production build
Distribution: lock verification and package dependency install
Bellhop plugin: README/link audit; runtime plugin and schema identities unchanged
Docs:         current-fact name scan and git diff check
```

Cross-repository gates:

- all five canonical local checkout directories exist;
- previous current checkout directory names no longer exist;
- current source contains no unlabeled old repository coordinate;
- Distribution lock validates exact commit, version, OpenAPI and source archive digests;
- Service resolves the Core AppHost contract without depending on Core source;
- Studio resolves the renamed Service OpenAPI coordinate;
- portable OOB-to-SHD behavior remains unchanged because runtime contracts are invariant.

## 8. Remote Publication Boundary

Local migration and validation may complete without GitHub authentication. Remote publication remains explicitly incomplete until GitHub confirms:

- `OpenOceanAcoustic/OpenOcean-Framework-Core` exists;
- `OpenOceanAcoustic/OpenOcean-Framework-Service` is Private with default branch `main`;
- `OpenOceanAcoustic/OpenOcean-Framework-Studio` is Private with default branch `main`;
- `OpenOceanAcoustic/OpenOcean-Framework-Distribution` is Private with default branch `main`;
- `OpenOceanAcoustic/OpenOcean-Framework-Docs` exists;
- local remotes point to those exact repositories.

The Bellhop reference plugin repository is `OpenOceanAcoustic/OpenOcean-Framework-Plugin-Bellhop`.

## 9. Exit Criteria

The rename gate is locally complete only when source references, local directories, component locks and tests all use the canonical family names. It is remotely complete only after all GitHub repositories exist with the required visibility and branches and all pushes succeed.
