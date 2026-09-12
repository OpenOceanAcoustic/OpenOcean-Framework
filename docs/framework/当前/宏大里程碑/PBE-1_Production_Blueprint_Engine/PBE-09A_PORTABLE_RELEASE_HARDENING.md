# PBE-09A Portable Alpha Release Hardening

Date: 2026-07-17

Status: Verified for `v0.0.1-alpha.1`; PBE-09 remains Implementing

## 1. Purpose And Boundary

PBE-09A turns the existing Windows release-candidate scripts into an auditable,
relocatable alpha package:

```text
OpenOcean-0.0.1-alpha.1-windows-x86_64.zip
  -> verify immutable manifest
  -> start self-contained FastAPI service
  -> ensure bundled OOB packages through the official Installer
  -> open the built Studio
  -> author and run OOB Compute -> OOB SHD Writer
  -> produce SHD, RunSnapshot and HTML Report
  -> drain Engine resources and shut down cleanly
```

The extracted product does not require Node.js, Python, MSYS2 or Framework
source code. Node.js, Python and GCC remain build/certification tools only.

This gate does not certify production coverage, sanitizer lanes, MSVC, long
soak, public licensing, remote deployment or malicious-plugin sandboxing.
Those facts are owned by PBE-09B.

## 2. Authoritative Release Facts

| Fact | Certified value |
| --- | --- |
| Product version | `0.0.1-alpha.1` |
| Source commit | `d777250ad9a446b15160c0f552bccfeb68575621` |
| Build | GCC 16.1.0 Release, Windows x86_64, UCRT |
| Manifest inventory | 366 files |
| ZIP bytes | 83,211,248 |
| ZIP SHA256 | `d14e43f601bad52f17d35a63ca9e6dc4179c42ab547ae2cefb19c3e8c5f62fe4` |
| Uncompressed bytes | 211,150,446 |
| Portable E2E SHD bytes | 4,092,088 |
| Portable E2E SHD SHA256 | `d408e9aba6463f294bfdabbfb3d5ef952589d75aefd5ac310c8ebb9241030528` |
| Snapshot / Report | 1 / 1 |
| Final resources | quiescent |
| Shutdown | graceful |
| Relocated restart | passed |

Generated evidence remains outside Git under:

```text
artifacts/releases/OpenOcean-0.0.1-alpha.1-windows-x86_64.zip
artifacts/releases/OpenOcean-0.0.1-alpha.1-windows-x86_64.zip.sha256
artifacts/releases/OpenOcean-0.0.1-alpha.1-windows-x86_64-portable-e2e.json
artifacts/releases/stage/OpenOcean-0.0.1-alpha.1-windows-x86_64/release-manifest.json
artifacts/v0.0.1-plugin-certification/certification-summary.json
```

The ZIP, build directories, PyInstaller intermediates, `node_modules` and
runtime workspaces are intentionally not committed.

## 3. Release Layout And Ownership

```text
OpenOcean-0.0.1-alpha.1-windows-x86_64/
  core/                 OpenOceanEngine/AppHost and runtime DLL closure
  runtime/              runtime host
  builder/              official APKG builder and validator
  installer/            official immutable APKG installer
  service/openocean_service/
                        PyInstaller onedir FastAPI service
  ui/                    built Studio static files only
  sdk/                   copyable SDK, CMake package, runtime and tools
  plugins/bundled/       OOB Compute and OOB SHD Writer APKG files
  examples/oob/          demo inputs and audit material
  licenses/              third-party notices
  start_openocean.ps1    localhost launcher and bundled-package ensure
  verify_openocean.ps1   immutable file/digest verification
  release-manifest.json  release fact source
```

`workspace/` is mutable user/runtime state and is created on first launch. It
is not part of the immutable manifest. Bundled packages are candidates, not a
prebuilt plugin store: startup calls Installer `ensure`, and the Installer
alone writes the registry.

## 4. Dependency And Path Closure

Staging uses a whitelist. It rejects test programs, old plugin stores,
`__pycache__`, `.pyc`, non-SDK static libraries, build caches and source/build
path leakage. A recursive PE audit verified these component roots:

| Component | PE files | Checked imports | Missing non-system dependencies |
| --- | ---: | ---: | ---: |
| core | 16 | 182 | 0 |
| runtime | 15 | 167 | 0 |
| builder | 16 | 184 | 0 |
| installer | 15 | 167 | 0 |
| frozen service | 65 | 208 | 0 |
| SDK runtime | 14 | 150 | 0 |
| SDK tools | 17 | 201 | 0 |

The audit resolves same-directory dependencies first and permits a nested
component dependency only when the filename has exactly one unambiguous match.
`libarchive-13.dll` and its transitive MinGW runtime closure are included.

Windows path persistence is UTF-8; filesystem and libarchive operations use
native wide paths. The Installer uses a wide-character Windows entrypoint.
The regression gate packages, installs and resolves an APKG below a directory
containing Chinese characters and spaces.

## 5. Service And Plugin Certification

The FastAPI service is frozen with Python 3.12 and PyInstaller 6.21.0 in
`onedir` mode. The launcher binds only to `127.0.0.1`, supports explicit port
and workspace selection, and shuts down the interactive AppHost through the
service lifespan. The certification harness captures the native process handle
before exit so a missing or nonzero exit code cannot be mistaken for success.

The exported SDK was copied into a fresh external build directory and built the
OOB project without Framework private sources:

| Package | Bytes | SHA256 | Certification |
| --- | ---: | --- | --- |
| `oob_compute.apkg` | 1,167,780 | `5d851a48fa1b37228669d06ef15e7a78e9d84f8a318b7a186b625a057830499d` | full |
| `oob_shd_writer.apkg` | 1,295,328 | `c8817191b95944b80af198c0c69a59a8935b79336c054756537365c55b865892` | health plus release E2E |

Compute full certification covers static facts, isolated install, registry
readback, worker health, Runner smoke, malformed-payload failure, immediate
healthy recovery and final resource quiescence. Writer output is exercised by
the real browser release E2E.

## 6. Portable Acceptance Procedure

The final ZIP was extracted below a path containing Chinese characters and
spaces. The service was launched with `PYTHONPATH` and all `OPENOCEAN_*`
overrides cleared and with development Python, Node.js and MSYS2 removed from
the service PATH.

The certified browser path was:

```text
verify manifest
-> start frozen service
-> GET /api/contract and Studio root
-> verify both bundled plugins in the registry
-> visible Studio OOB Compute -> OOB SHD Writer flow
-> Validate -> Run
-> verify SHD, Snapshot, Report and resource quiescence
-> graceful shutdown
-> move the complete release directory
-> verify manifest and start again
```

Playwright reported 1/1 passed. No portable AppHost, worker or shared-artifact
allocation remained after shutdown.

## 7. Verification Evidence

Executed gates:

```powershell
cmake --preset gcc-release --fresh
cmake --build --preset gcc-release -j 4
ctest --test-dir build/gcc-release --output-on-failure
# 97/97 passed

python -m pytest py/tests -q
# 34 passed, 1 skipped

npm --prefix ui run test
# 17 files, 52 tests passed

npm --prefix ui run build
# TypeScript and Vite production build passed

powershell -File scripts/certify_v0_0_1_plugins.ps1 -Preset gcc-release
# external OOB tests 3/3; Compute full; Writer health

powershell -File scripts/stage_v0_0_1.ps1 -Preset gcc-release
# manifest and dependency closure passed

powershell -File scripts/certify_v0_0_1_portable.ps1
# portable browser E2E, relocation and shutdown passed
```

The Vite build reports one non-blocking bundle-size warning for the 655.66 kB
main JavaScript chunk. PBE-09A records this as an optimization backlog, not a
functional failure.

## 8. PBE-09B Blocking Work

PBE-09 and M00-M20 Production Closure remain open until all of the following
are backed by fresh evidence:

1. PBE-1 line coverage at least 95%, branch coverage at least 90%, and the
   critical Core execution chain at least 90% line coverage.
2. clang-cl ASAN and WSL GCC UBSAN release lanes.
3. Windows MSVC Debug compatibility and the declared compiler matrix.
4. Real 1-hour nightly and 8-hour release soak reports with zero final active
   runs, leases, shared allocations and managed work directories.
5. Public-license decision and final release audit before external publication.

Therefore `v0.0.1-alpha.1` is a verified internal portable alpha, not a
production-certified release and not `Production Closed`.
