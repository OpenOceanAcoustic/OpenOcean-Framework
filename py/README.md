# OpenOcean FastAPI Service Adapter

This Python package exposes a local FastAPI control layer for the C++ OpenOcean Framework.

The v1 service does not call Runner, ProcessPool, SharedArtifactStore, or plugin code directly. It generates headless `openocean_app_host` scenario JSON and lets the C++ Application Facade remain the backend truth source.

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

## Boundary

- Reports come from RunSnapshot-derived HTML.
- Plugin execution remains process-isolated.
- Graph patching is delegated to `openocean_app_host export_graph_json`.
- v1 uses HTTP polling, not WebSocket.
- v1 does not implement true running-time pause/cancel.
