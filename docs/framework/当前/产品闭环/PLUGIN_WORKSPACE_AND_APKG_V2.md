# Plugin Workspace and APKG v2

Date: 2026-07-13
Status: Implemented / Functional Security Gates Passed

## Workspace Contract

An external plugin workspace consumes only the copyable SDK bundle produced in
`bin/<preset>/sdk`. It may vendor or pin OOB source code, but it must not include
Framework private source files.

```text
OpenOcean-Framework-Plugin-Bellhop/
  sdk/
  oob/
  plugins/oob_demo/
  plugins/oob_artifact_adapter/
  plugins/file_export/
  dist/*.apkg
```

## Package Contract

APKG v2 is a ZIP container with a safe relative-path inventory. It includes
package metadata, manifest, canonical interfaces, editor metadata, process
worker, runtime DLL dependencies, license and digests. Inspection and
installation reject path traversal, absolute paths, links, duplicate entries,
unsupported ABI/schema metadata, missing runtime dependencies and digest
mismatch.

Installation extracts into an isolated staging directory and atomically
publishes to `<backend-bin>/plugins/<plugin-id>/<version>`. A failed operation
must not alter the active registry generation or leave a partial package.
Temporary install and backup paths use short transaction tokens so long plugin
IDs cannot exceed the Windows path budget. Registry and package publication are
rolled back together if registry persistence or generation activation fails.

## Compatibility

Directory APKG v1 remains an authoring and test fixture format. Published
external packages use ZIP APKG v2 through `pack_apkg_archive`. Inspector and
installer accept both forms during the compatibility period. ZIP extraction
rejects absolute paths, traversal, links, duplicate entries, non-regular files,
entry-count overflow and total-size overflow before package digest validation.
FastAPI local-path installation and browser upload accept compressed APKG v2;
legacy directory upload remains available for compatibility tests.
