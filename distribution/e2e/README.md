# Real product browser checks

`support/run-real-e2e.mjs` starts the actual FastAPI Service, its native C++
AppHost, and Studio's Vite server on independent local ports. Tests in `real/`
use the real REST endpoints. The orchestration awaits Playwright asynchronously
so Service output continues to drain while browser actions run.

For the self-contained nested CoreChain scenario, first build
`openocean_app_host`, `openocean_plugin_builder`, and
`oo_process_pool_mock_worker`; install Service dependencies and run `npm ci`
in both `studio/` and `distribution/`. On Linux, from the repository root:

```sh
OPENOCEAN_E2E_FIXTURE=core-chain \
OPENOCEAN_E2E_SPEC=nested-core-chain \
OPENOCEAN_E2E_PYTHON=/path/to/venv/bin/python \
node distribution/e2e/support/run-real-e2e.mjs
```

Executable locations may be overridden with `OPENOCEAN_APP_HOST`,
`OPENOCEAN_PLUGIN_BUILDER`, and `OPENOCEAN_MOCK_WORKER`. The worker is the native
CoreChain reference test worker; these checks verify Framework integration,
not a Bellhop algorithm or external plugin certification. The default `oob`
fixture retains the existing `OPENOCEAN_OOB_PLUGIN_DIST` requirement.

The nested scenario creates source assets through the real REST API and
Official Builder, then uses browser interaction to browse A → B → C, derive C,
edit and publish its working copy, and explicitly update the parent reference.
It checks immutable source identity, persisted edits, unchanged wiring, stale
revision refusal, incompatible interface refusal, and real nested execution.
Evidence includes each installed dependency lock and the final native snapshot,
including the complete compiled dependency closure and actual internal node
records with source assets, call paths, parent frames and lifecycle facts.
A separate scenario verifies that a malformed control draft receives native
compiler diagnostics in Studio and never starts a run.

`OPENOCEAN_E2E_GREP` optionally selects a test title.
`OPENOCEAN_E2E_SPEC` overrides the selected fixture's default test files.
Reports, screenshots and
traces are written under `distribution/`; JSON evidence is attached to the
Playwright report. `OPENOCEAN_E2E_KEEP_WORKSPACE=1` retains the isolated
`build/pbe08-real-e2e` workspace after success. Every invocation recreates only
that owned workspace. Linux shutdown first allows the Service to close its
AppHost, then cleans residual descendants in the test's own process groups.


The `raymode` fixture consumes the exactly locked Bellhop 0.2.0 packages through
`OPENOCEAN_RAYMODE_PLUGIN_DIST`. It installs both packages through Studio, edits
an explicit small model grid through visible fields, connects nine field bindings,
runs the real worker, verifies SHD content against the native Snapshot digest,
checks resource drain, then tests wire/node removal. Use the same orchestration
command with `OPENOCEAN_E2E_FIXTURE=raymode`. The process-only AppHost model test
and this true Service/browser flow are separate evidence; neither certifies all
physical numerical models or Windows production support.
