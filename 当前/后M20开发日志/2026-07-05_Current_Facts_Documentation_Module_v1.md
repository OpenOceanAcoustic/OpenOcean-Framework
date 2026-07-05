# Current-Facts Documentation Module v1

Status: Implemented, awaiting full regression verification

## Purpose

This slice closes the sixth post-M20 completeness goal: Current-Facts
Documentation Module.

The project now has enough moving parts that stale docs can easily steer later
agents into old plans. This slice adds a small executable documentation gate and
fixes the current fact sources that were already known to drift.

## Code Facts

- New lint module:
  - `py/openocean_service/docs_facts.py`
- New tests:
  - `py/tests/test_current_facts_docs.py`
- Updated service README:
  - `py/README.md`

## Docs Facts

- Updated current fact baseline:
  - `当前/CODE_FACT_BASELINE.md`
- Updated post-M20 changelog:
  - `当前/POST_M20_DEVELOPMENT_CHANGELOG.md`
- Updated six-goal progress ledger:
  - `当前/后M20开发日志/2026-07-05_PostM20_Completeness_Goals.md`

## What Changed

- `py/README.md` now describes the current FastAPI chain:

```text
FastAPI
  -> InteractiveAppHostAdapter
  -> openocean_app_host interactive
  -> OpenOceanEngine
  -> Runner
  -> RunSnapshot / HTML report
```

- The old scenario-only wording was removed. Scenario mode remains a
  compatibility/test path, not the current service control path.
- `CODE_FACT_BASELINE.md` no longer lists stale facts as literal bullets that
  machines may misread. It now states positive current corrections:
  - Core does not freeze a unified acoustic physical payload.
  - Bellhop is M20+N/OOB plugin work, not M14 Core mainline.
  - `.apkg` v1 is a directory package.
  - Python plugin execution remains process/protocol oriented by default.

## Lint Gate

`docs_facts.py` detects:

- common mojibake markers;
- stale phrases such as scenario-only FastAPI claims;
- claims that SDK/ProcessPool are M21;
- claims that Core owns a unified acoustic physical payload.

The test scans both code-repo docs and the adjacent docs repository when it is
checked out next to the code repository.

## Design Boundary

This slice does not rewrite historical archives and does not edit every
historical development log. Historical entries may mention old designs as
history. The gate focuses on authoritative current fact sources and service
README material that future agents and UI work will read first.

## Acceptance

Executed targeted verification:

```powershell
C:\Users\ly\AppData\Local\Programs\Python\Python312\python.exe -m pytest py/tests/test_current_facts_docs.py -q
```

Observed result:

- `3 passed`.

## Follow-ups

- Expand the authoritative docs list if a new current fact entrypoint is added.
- Add a CI step for the current-facts lint once the docs repository checkout is
  available in CI.
- Keep historical archive files out of this gate unless they are promoted back
  into current planning paths.
