from __future__ import annotations

from pathlib import Path
from time import sleep, time

from fastapi.testclient import TestClient


def minimal_graph() -> dict:
    return {
        "id": "py.fastapi.empty",
        "metadata": {
            "name": "FastAPI empty graph",
            "version": 1,
            "description": "Service adapter graph smoke.",
            "ui": {},
        },
        "nodes": [],
        "edges": [],
        "subgraphs": [],
    }


def wait_for_run(client: TestClient, run_id: str, timeout: float = 20.0) -> dict:
    deadline = time() + timeout
    latest: dict = {}
    while time() < deadline:
        response = client.get(f"/runs/{run_id}")
        assert response.status_code == 200, response.text
        latest = response.json()
        if latest["lifecycle"] in {"completed", "failed", "cancelled", "paused"}:
            return latest
        sleep(0.1)
    raise AssertionError(f"run did not finish: {latest}")


def test_health_and_session_lifecycle(client: TestClient) -> None:
    health = client.get("/health")
    assert health.status_code == 200
    assert health.json()["ok"] is True
    assert health.json()["service"] == "openocean_fastapi_service"

    created = client.post("/sessions", json={"session_id": "py.session"})
    assert created.status_code == 200
    assert created.json()["session_id"] == "py.session"

    duplicate = client.post("/sessions", json={"session_id": "py.session"})
    assert duplicate.status_code == 400
    assert duplicate.json()["ok"] is False

    listed = client.get("/sessions")
    assert listed.status_code == 200
    assert listed.json()["sessions"][0]["session_id"] == "py.session"

    deleted = client.delete("/sessions/py.session")
    assert deleted.status_code == 200
    assert deleted.json()["ok"] is True


def test_graph_set_get_patch_validate(client: TestClient) -> None:
    assert client.post("/sessions", json={"session_id": "graph.session"}).status_code == 200

    set_response = client.put(
        "/sessions/graph.session/graph",
        json={"graph_json": minimal_graph()},
    )
    assert set_response.status_code == 200, set_response.text
    assert set_response.json()["graph_revision"] == 1

    graph = client.get("/sessions/graph.session/graph")
    assert graph.status_code == 200
    assert graph.json()["graph_json"]["id"] == "py.fastapi.empty"

    patch = client.patch(
        "/sessions/graph.session/graph",
        json={
            "operations": [
                {
                    "kind": "set_graph_metadata",
                    "metadata": {
                        "name": "Patched graph",
                        "version": 2,
                        "description": "Patched through C++ app_host.",
                        "ui": {},
                    },
                }
            ]
        },
    )
    assert patch.status_code == 200, patch.text
    assert patch.json()["graph_revision"] == 2

    validate = client.post("/sessions/graph.session/graph/validate")
    assert validate.status_code == 200, validate.text
    assert "result" in validate.json()


def test_app_host_missing_is_structured(tmp_path: Path, repo_root: Path) -> None:
    from openocean_service.config import ServiceConfig
    from openocean_service.main import create_app

    app = create_app(
        ServiceConfig(
            repo_root=repo_root,
            workspace_root=tmp_path / "workspace",
            plugin_store_root=tmp_path / "store",
            app_host_path=tmp_path / "missing_app_host.exe",
        )
    )
    client = TestClient(app)
    response = client.get("/plugins")
    assert response.status_code == 502
    assert response.json()["status"]["code"] == "FileNotFound"


def test_plugin_sample_run_snapshot_report(
    client: TestClient,
    bellhop_apkg: Path,
) -> None:
    install = client.post("/plugins/install", json={"apkg_path": str(bellhop_apkg)})
    assert install.status_code == 200, install.text
    assert install.json()["plugin_id"] == "openocean.acoustic.bellhop2d"

    plugins = client.get("/plugins")
    assert plugins.status_code == 200
    assert plugins.json()["package_count"] == 1

    assert client.post("/sessions", json={"session_id": "oob.session"}).status_code == 200
    loaded = client.post(
        "/sessions/oob.session/graph/load-installed-sample",
        json={"plugin_id": "openocean.acoustic.bellhop2d", "plugin_version": "0.1.0"},
    )
    assert loaded.status_code == 200, loaded.text

    validate = client.post("/sessions/oob.session/graph/validate")
    assert validate.status_code == 200, validate.text
    assert validate.json()["ok"] is True

    started = client.post(
        "/sessions/oob.session/runs",
        json={"run_id": "fastapi-oob-run", "workflow_name": "FastAPI OOB smoke"},
    )
    assert started.status_code == 200, started.text
    assert started.json()["lifecycle"] == "running"

    run = wait_for_run(client, "fastapi-oob-run")
    assert run["lifecycle"] == "completed", run
    assert run["snapshot_path"]
    assert run["report_path"]

    snapshot = client.get("/runs/fastapi-oob-run/snapshot")
    assert snapshot.status_code == 200, snapshot.text
    assert "openocean.acoustic.bellhop2d" in snapshot.json()["content"]
    assert "sdk.log.enabled" in snapshot.json()["content"]

    report = client.get("/runs/fastapi-oob-run/report")
    assert report.status_code == 200, report.text
    assert "OpenOcean RunSnapshot Report" in report.json()["content"]

    events = client.get("/runs/fastapi-oob-run/events")
    assert events.status_code == 200
    assert events.json()["event_count"] >= 1


def test_interactive_run_locks_graph_and_exposes_control_endpoints(
    client: TestClient,
    bellhop_apkg: Path,
) -> None:
    install = client.post("/plugins/install", json={"apkg_path": str(bellhop_apkg)})
    assert install.status_code == 200, install.text

    assert client.post("/sessions", json={"session_id": "interactive.session"}).status_code == 200
    loaded = client.post(
        "/sessions/interactive.session/graph/load-installed-sample",
        json={"plugin_id": "openocean.acoustic.bellhop2d", "plugin_version": "0.1.0"},
    )
    assert loaded.status_code == 200, loaded.text

    started = client.post(
        "/sessions/interactive.session/runs",
        json={"run_id": "interactive-fastapi-run", "workflow_name": "Interactive FastAPI smoke"},
    )
    assert started.status_code == 200, started.text
    assert started.json()["lifecycle"] == "running"

    blocked_patch = client.patch(
        "/sessions/interactive.session/graph",
        json={
            "operations": [
                {
                    "kind": "set_graph_metadata",
                    "metadata": {
                        "name": "Should be blocked",
                        "version": 2,
                        "description": "Active run graph edits are forbidden.",
                        "ui": {},
                    },
                }
            ]
        },
    )
    assert blocked_patch.status_code == 400
    assert "active" in blocked_patch.json()["status"]["message"]

    status = client.get("/runs/interactive-fastapi-run")
    assert status.status_code == 200, status.text
    assert status.json()["run_id"] == "interactive-fastapi-run"
    assert status.json()["lifecycle"] in {"running", "completed", "failed", "cancelled", "paused"}

    events = client.get("/runs/interactive-fastapi-run/events")
    assert events.status_code == 200, events.text
    assert events.json()["run_id"] == "interactive-fastapi-run"
    assert "events" in events.json()

    missing_pause = client.post("/runs/missing-run/pause", json={"reason": "operator"})
    assert missing_pause.status_code == 404

    run = wait_for_run(client, "interactive-fastapi-run")
    assert run["lifecycle"] == "completed", run

    bad_resume = client.post(
        "/runs/interactive-fastapi-run/resume",
        json={"run_id": "should-not-resume", "workflow_name": "Bad resume"},
    )
    assert bad_resume.status_code == 400
    assert "paused" in bad_resume.json()["status"]["message"]


def test_interactive_cancel_request_is_forwarded_to_host(
    client: TestClient,
    bellhop_apkg: Path,
) -> None:
    assert client.post("/plugins/install", json={"apkg_path": str(bellhop_apkg)}).status_code == 200
    assert client.post("/sessions", json={"session_id": "cancel.session"}).status_code == 200
    loaded = client.post(
        "/sessions/cancel.session/graph/load-installed-sample",
        json={"plugin_id": "openocean.acoustic.bellhop2d", "plugin_version": "0.1.0"},
    )
    assert loaded.status_code == 200, loaded.text

    started = client.post(
        "/sessions/cancel.session/runs",
        json={"run_id": "interactive-cancel-run", "workflow_name": "Interactive cancel smoke"},
    )
    assert started.status_code == 200, started.text

    cancelled = client.post("/runs/interactive-cancel-run/cancel")
    assert cancelled.status_code == 200, cancelled.text
    assert cancelled.json()["lifecycle"] == "cancelled"

    run = wait_for_run(client, "interactive-cancel-run")
    assert run["lifecycle"] in {"cancelled", "completed", "failed"}, run
