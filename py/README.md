# OpenOcean FastAPI Service Adapter

This Python package exposes the local HTTP control plane for the C++ OpenOcean
Framework. It is a thin adapter, not a second engine.

Current default chain:

```text
FastAPI
  -> InteractiveAppHostAdapter
  -> openocean_app_host interactive
  -> OpenOceanEngine
  -> Runner
  -> RunSnapshot / HTML report
```

The service must not call Runner, ProcessPool, SharedArtifactStore, or plugin
workers directly. Those remain behind `OpenOceanEngine` and `openocean_app_host`.

## Run

```powershell
python -m uvicorn openocean_service.main:app --app-dir py --host 127.0.0.1 --port 8765
```

Optional environment variables:

```text
OPENOCEAN_REPO_ROOT
OPENOCEAN_SERVICE_WORKSPACE
OPENOCEAN_PLUGIN_STORE
OPENOCEAN_APP_HOST
```

## Current Capabilities

- Health, config, state, cleanup, reconcile, and recent-log ops endpoints.
- Plugin install/list/inspect through AppHost and the framework plugin store.
- Session create/list/delete and graph set/get/patch.
- Backend socket helpers for value controls and sink nodes.
- Graph validation through the Runner compile path.
- Interactive run start, status polling, event polling, cooperative pause,
  cancel, resume, snapshot read, and report read.

## Boundaries

- Reports come from RunSnapshot-derived HTML, not service logs.
- Plugin execution remains process-isolated.
- Runtime facts remain owned by Runner, RunSnapshot, and AppHost events.
- HTTP polling is the v1 UI observation mechanism; WebSocket is a later layer.
- Pause, cancel, and resume are cooperative engine semantics. They are not a
  promise to forcibly kill arbitrary third-party algorithms mid-call.
- The legacy AppHost scenario mode remains useful for compatibility tests, but
  it is not the current service control path.
