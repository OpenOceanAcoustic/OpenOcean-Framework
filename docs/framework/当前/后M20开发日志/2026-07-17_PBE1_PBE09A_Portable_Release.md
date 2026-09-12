# 2026-07-17 PBE-09A Portable Alpha Release

Status: Verified for phase scope

## Code Facts

- Central product version: `VERSION = 0.0.1-alpha.1`.
- Release build output: `bin/gcc-release/`.
- Self-contained service: Python 3.12 + PyInstaller 6.21.0 `onedir`.
- Bundled packages are installed through idempotent Installer `ensure`; no
  prewritten plugin registry is shipped.
- Runtime dependencies are recursively audited per component.
- APKG archive I/O and plugin-store persistence support Windows Unicode paths.
- Portable certification verifies shutdown, resource drain and relocation.

Release implementation commits:

```text
c0b6bc6 centralize v0.0.1 alpha version
b3ea469 close Windows runtime dependencies
17c342e package self contained service
a3c51fe harden portable release staging
cb6c735 stabilize relative plugin store test
b4c5a81 certify relocated OOB workflow
151420d generate nested SDK sample payloads
cd4b6e3 audit nested portable dependencies
43f9912 load portable archive runtime
ab6ddde support Unicode portable paths
d777250 harden portable process certification
```

## Acceptance Facts

- C++ Release: 97/97 tests passed.
- Python: 34 passed, 1 skipped.
- Studio: 17 test files and 52 tests passed; production build passed.
- External OOB SDK build: 3/3 tests passed.
- OOB Compute: full APKG certification passed.
- OOB SHD Writer: health certification and real browser write path passed.
- Portable browser E2E: 1/1 passed in a Chinese/space path.
- Relocated release verification and second startup passed.
- Final Engine resources were quiescent; service shutdown was graceful.

Final artifact:

```text
artifacts/releases/OpenOcean-0.0.1-alpha.1-windows-x86_64.zip
bytes: 83211248
sha256: d14e43f601bad52f17d35a63ca9e6dc4179c42ab547ae2cefb19c3e8c5f62fe4
source commit: d777250ad9a446b15160c0f552bccfeb68575621
```

The generated ZIP and reports are not committed to Git.

## Boundary And Follow-up

PBE-09A does not close PBE-09. PBE-09B still owns LCOV/branch coverage,
clang-cl ASAN, WSL UBSAN, MSVC, one-hour and eight-hour soak, public licensing
and the final production audit. No new Blueprint, control-flow, Stable ABI or
water-acoustic Core semantics were introduced by this slice.
