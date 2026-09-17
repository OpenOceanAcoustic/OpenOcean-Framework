from __future__ import annotations

import os
from pathlib import Path
from time import time

from fastapi.testclient import TestClient

from openocean_service.config import ServiceConfig
from openocean_service.main import create_app


def _age(path: Path, seconds: int) -> None:
    past = time() - seconds
    os.utime(path, (past, past))


def test_ops_health_config_state_and_logs(client: TestClient) -> None:
    health = client.get("/ops/health")
    assert health.status_code == 200
    assert health.json()["ok"] is True
    assert health.json()["status"] == "ok"
    assert health.json()["product_version"] == "0.0.2-alpha.1"
    assert health.json()["source_commit"]
    assert health.json()["build_type"]
    assert health.json()["target_arch"]

    config = client.get("/ops/config")
    assert config.status_code == 200
    body = config.json()
    assert body["ok"] is True
    assert body["service_state_root"]
    assert body["app_host_path"]
    assert "payload" not in body

    state = client.get("/ops/state")
    assert state.status_code == 200
    assert state.json()["ok"] is True
    assert "service_log_bytes" in state.json()

    logs = client.get("/ops/logs/recent?limit=200")
    assert logs.status_code == 200
    assert logs.json()["ok"] is True
    assert logs.json()["limit"] == 200
    assert isinstance(logs.json()["lines"], list)


def test_ops_resources_reads_engine_resource_ledger(client: TestClient) -> None:
    response = client.get("/ops/resources")

    assert response.status_code == 200, response.text
    body = response.json()
    assert body["ok"] is True
    assert body["quiescent"] is True
    assert body["sample_count"] >= 1
    assert body["dropped_count"] == 0
    assert body["current"]["active_runs"] == 0
    assert body["current"]["active_process_leases"] == 0
    assert body["current"]["shared_allocations"] == 0
    assert body["peak"]["active_runs"] >= 0
    assert body["status"]["code"] == "Ok"


def test_ops_health_degraded_when_app_host_missing(tmp_path: Path, repo_root: Path) -> None:
    app = create_app(
        ServiceConfig(
            repo_root=repo_root,
            workspace_root=tmp_path / "workspace",
            plugin_store_root=tmp_path / "store",
            app_host_path=tmp_path / "missing_app_host.exe",
        )
    )
    response = TestClient(app).get("/ops/health")
    assert response.status_code == 200
    body = response.json()
    assert body["ok"] is False
    assert body["status"] == "degraded"
    assert any(check["name"] == "app_host" and not check["ok"] for check in body["checks"])


def test_ops_runs_filter_and_reconcile(client: TestClient) -> None:
    service = client.app.state.engine_service
    session = service.store.create_session("ops.reconcile.session")
    run = service.store.create_run("ops-stuck-run", session.session_id)
    run.created_unix = time() - 7200
    run.updated_unix = time() - 7200
    service.store.save_run(run, touch=False)
    session.active_run_id = run.run_id
    session.lifecycle = "running"
    service.store.save_session(session)

    def reject_full_record_scan(*_args, **_kwargs):
        raise AssertionError("ops history must use the rebuildable metadata index")

    service.store.list_runs = reject_full_record_scan

    running = client.get("/ops/runs?lifecycle=running")
    assert running.status_code == 200
    assert [item["run_id"] for item in running.json()["runs"]] == ["ops-stuck-run"]

    dry = client.post("/ops/runs/reconcile", json={"dry_run": True, "stuck_seconds": 1})
    assert dry.status_code == 200
    assert dry.json()["candidates"] == ["ops-stuck-run"]
    assert dry.json()["reconciled"] == []
    assert service.store.get_run("ops-stuck-run").lifecycle == "running"

    applied = client.post("/ops/runs/reconcile", json={"dry_run": False, "stuck_seconds": 1})
    assert applied.status_code == 200
    assert applied.json()["reconciled"] == []
    uncertain = service.store.get_run("ops-stuck-run")
    assert uncertain.lifecycle == "running"
    assert uncertain.needs_reconciliation
    assert service.store.get_session("ops.reconcile.session").active_run_id == "ops-stuck-run"


def test_ops_cleanup_dry_run_apply_boundaries(client: TestClient) -> None:
    service = client.app.state.engine_service
    config = service.config
    config.scenarios_root.mkdir(parents=True, exist_ok=True)
    config.results_root.mkdir(parents=True, exist_ok=True)
    config.plugin_store_root.mkdir(parents=True, exist_ok=True)

    scenario = config.scenarios_root / "old.json"
    result = config.results_root / "old.result.json"
    plugin_store_file = config.plugin_store_root / "keep.txt"
    scenario.write_text("{}", encoding="utf-8")
    result.write_text("{}", encoding="utf-8")
    plugin_store_file.write_text("keep", encoding="utf-8")
    _age(scenario, 7200)
    _age(result, 7200)
    _age(plugin_store_file, 7200)

    completed = service.store.create_run("ops-completed-run", "cleanup.session")
    completed.lifecycle = "completed"
    completed.created_unix = time() - 172800
    completed.updated_unix = time() - 172800
    service.store.save_run(completed, touch=False)
    artifact_dir = service.store.run_artifact_root(completed.run_id)
    artifact_dir.mkdir(parents=True, exist_ok=True)
    (artifact_dir / "snapshot.json").write_text("{}", encoding="utf-8")

    running = service.store.create_run("ops-running-run", "cleanup.session")
    running.created_unix = time() - 172800
    running.updated_unix = time() - 172800
    service.store.save_run(running, touch=False)

    request = {
        "scenario_retention_seconds": 1,
        "result_retention_seconds": 1,
        "run_retention_seconds": 1,
    }
    dry = client.post("/ops/cleanup/dry-run", json=request)
    assert dry.status_code == 200, dry.text
    assert dry.json()["dry_run"] is True
    assert dry.json()["candidates"] == []
    applied = client.post("/ops/cleanup/apply", json=request)
    assert applied.status_code == 200, applied.text
    assert applied.json()["deleted"] == []
    assert scenario.exists()
    assert result.exists()
    assert service.store.run_record_path("ops-completed-run").exists()
    assert artifact_dir.exists()
    assert service.store.run_record_path("ops-running-run").exists()
    assert plugin_store_file.exists()

    # Previously issued plans cannot bypass the new ownership requirement.
    from openocean_service.services.ops_service import CleanupCandidate, OpsService
    stale = [CleanupCandidate("result", result, result.stat().st_size, "old retention plan"),
             CleanupCandidate("cache", artifact_dir, 0, "untrusted relabelled history")]
    outcome = OpsService(service).cleanup_apply(stale)
    assert outcome["deleted"] == []
    assert len(outcome["skipped"]) == 2
    assert result.exists() and artifact_dir.exists()


def test_resource_exhaustion_is_http_429(service_config: ServiceConfig) -> None:
    from openocean_service.adapters.app_host import AppHostError
    app = create_app(service_config)
    @app.get("/__test_exhaustion")
    def exhausted():
        raise AppHostError("capacity reached", status={
            "code": "ResourceExhausted", "message": "four runs active",
            "field_path": "max_concurrent_runs"})
    with TestClient(app) as client:
        response = client.get("/__test_exhaustion")
        assert response.status_code == 429
        assert response.json()["status"]["field_path"] == "max_concurrent_runs"
