from __future__ import annotations

from pathlib import Path
from time import sleep, time

from fastapi.testclient import TestClient

from openocean_service.models.contract import CONTRACT_VERSION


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


def test_contract_endpoint_and_openapi_are_ui_ready(client: TestClient) -> None:
    assert CONTRACT_VERSION == "openocean.service.rest.v1"
    contract = client.get("/contract")
    assert contract.status_code == 200, contract.text
    body = contract.json()
    assert body["contract_version"] == CONTRACT_VERSION
    assert body["product_version"] == "0.0.2-alpha.1"
    assert body["framework_version"] == "0.0.2-alpha.1"
    assert body["service_version"] == "0.0.2-alpha.1"
    assert body["studio_version"] == "0.0.2-alpha.1"
    assert body["contract_versions"] == {
        "app_host": "openocean.app_host.control.v1",
        "rest": "openocean.service.rest.v1",
    }
    assert body["source_commit"]
    assert body["build_type"]
    assert body["target_arch"]
    assert "running" in body["lifecycle_states"]
    assert "pause" in body["run_controls"]
    assert "completed_with_recovery" in body["run_outcomes"]
    assert body["control_policy"]["unhandled_failure"] == "graph_failed"
    assert body["control_policy"]["default_route_is_edge"] is False
    assert body["error_envelope"]["status"]["field_path"]
    assert "GET /runs/{run_id}/events" in body["event_polling"]
    assert body["app_control_contract_version"] == "openocean.app_host.control.v1"
    command_names = {item["name"] for item in body["app_host_commands"]}
    assert "create_session" in command_names
    assert "create_value_control_for_socket" in command_names
    assert "start_run" in command_names
    assert "request_pause" in command_names
    assert "submit_external_event" in command_names
    assert "close_external_event_input" in command_names
    assert "simulation_status" in command_names
    assert "events_since" in command_names
    assert "create_project" in command_names
    assert "apply_blueprint_transaction" in command_names
    assert "inspect_composite_package" in command_names
    assert "resolve_package_dependency_graph" in command_names
    assert "derive_composite_to_project" in command_names
    assert "build_composite_package" in command_names
    assert "validate_composite_package" in command_names
    create_session = next(item for item in body["app_host_commands"] if item["name"] == "create_session")
    assert create_session["required_fields"] == ["session_id"]
    assert create_session["category"] == "session"
    endpoint_paths = {item["path"] for item in body["endpoints"]}
    assert "/sessions/{session_id}/blueprint" in endpoint_paths
    assert "/sessions/{session_id}/graph" in endpoint_paths
    assert "/runs/{run_id}/resume" in endpoint_paths
    assert body["graph_editing"]["authoring_fact_source"] == "BlueprintDocument v1"
    assert "expected_revision" in body["graph_editing"]["revision_rule"]

    alias = client.get("/api/contract")
    assert alias.status_code == 200
    assert alias.json()["contract_version"] == CONTRACT_VERSION

    openapi = client.get("/openapi.json")
    assert openapi.status_code == 200
    spec = openapi.json()
    for path in [
        "/contract",
        "/blueprint/node-templates",
        "/sessions",
        "/sessions/{session_id}/blueprint",
        "/sessions/{session_id}/graph",
        "/sessions/{session_id}/graph/socket-control",
        "/sessions/{session_id}/graph/socket-sink",
        "/sessions/{session_id}/graph/execution-model",
        "/sessions/{session_id}/graph/flow-nodes",
        "/sessions/{session_id}/graph/exec-connections",
        "/sessions/{session_id}/runs",
        "/runs/{run_id}",
        "/runs/{run_id}/events",
        "/runs/{run_id}/trace/summary",
        "/runs/{run_id}/trace",
        "/runs/{run_id}/simulation/events",
        "/runs/{run_id}/simulation/close",
        "/runs/{run_id}/simulation",
        "/sessions/{session_id}/debug-runs",
        "/debug/{debug_session_id}",
        "/debug/{debug_session_id}/step-into",
        "/debug/{debug_session_id}/watch-values",
        "/runs/{run_id}/snapshot",
        "/runs/{run_id}/report",
        "/ops/health",
        "/plugins/install",
        "/plugins/{plugin_id}/{plugin_version}/inspect",
        "/plugins/{plugin_id}/{plugin_version}/composite",
        "/plugins/{plugin_id}/{plugin_version}/composite/dependencies",
        "/plugins/composites/validate",
        "/projects",
        "/projects/{project_id}/composites/derive",
        "/projects/{project_id}/composites/build",
        "/projects/{project_id}/assets",
        "/projects/{project_id}/assets/{asset_id}",
        "/projects/{project_id}/assets/{asset_id}/restore",
        "/projects/{project_id}/assets/{asset_id}/language",
        "/projects/{project_id}/node-templates",
        "/projects/{project_id}/transactions",
    ]:
        assert path in spec["paths"]
    schemas = spec["components"]["schemas"]
    for schema_name in [
        "StatusPayload",
        "ErrorResponse",
        "RunResponse",
        "EventsResponse",
        "TraceSummaryResponse",
        "TraceEventsResponse",
        "GraphPatchRequest",
        "BlueprintDocumentResponse",
        "SetBlueprintDocumentRequest",
        "GraphMutationResponse",
        "NodeTemplatesResponse",
        "SocketControlRequest",
        "SocketSinkRequest",
        "SetExecutionModelRequest",
        "CreateFlowNodeRequest",
        "ConnectExecSocketsRequest",
        "ContractResponse",
        "DebugRunRequest",
        "DebugStatusResponse",
        "AssetResponse",
        "CreateBlueprintAssetRequest",
        "UpdateBlueprintAssetRequest",
        "UpdateBlueprintLanguageRequest",
        "CompositeInspectionResponse",
        "CompositeDependencyGraphResponse",
        "DeriveCompositeRequest",
        "CompositeDerivationResponse",
        "BuildCompositeRequest",
        "CompositeBuildResponse",
        "ValidateCompositeRequest",
        "CompositeValidationResponse",
    ]:
        assert schema_name in schemas
    assert spec["info"]["version"] == CONTRACT_VERSION


def test_composite_routes_forward_to_cpp_contract(client: TestClient, tmp_path: Path) -> None:
    missing = client.get("/plugins/missing.composite/1.0.0/composite")
    assert missing.status_code == 404
    assert missing.json()["status"]["code"] in {"FileNotFound", "MissingDependency"}

    dependencies = client.get(
        "/plugins/missing.composite/1.0.0/composite/dependencies"
    )
    assert dependencies.status_code == 404

    validation = client.post(
        "/plugins/composites/validate",
        json={"package_path": str(tmp_path / "missing.apkg"), "profile": "static"},
    )
    assert validation.status_code == 404

    created = client.post(
        "/projects", json={"project_root": "projects/composite", "name": "composite"}
    )
    assert created.status_code == 200, created.text
    project_id = created.json()["project"]["project_id"]
    derive = client.post(
        f"/projects/{project_id}/composites/derive",
        json={"plugin_id": "missing.composite", "plugin_version": "1.0.0"},
    )
    assert derive.status_code == 404

    build = client.post(
        f"/projects/{project_id}/composites/build",
        json={
            "source_plugin_id": "missing.composite",
            "source_plugin_version": "1.0.0",
            "plugin_id": "derived.composite",
            "plugin_version": "1.1.0",
            "display_name": "Derived",
            "output_path": "derived.apkg",
        },
    )
    assert build.status_code == 404


def test_validation_errors_use_contract_envelope(client: TestClient) -> None:
    response = client.post("/sessions", json="not-an-object")
    assert response.status_code == 422
    body = response.json()
    assert body["ok"] is False
    assert body["status"]["code"] == "InvalidArgument"
    assert body["status"]["field_path"]
    assert body["status"]["suggestion"]


def test_ui_ready_e2e_stays_on_fastapi_control_plane(
    client: TestClient,
    core_chain_apkg: Path,
) -> None:
    install = client.post("/plugins/install", json={"apkg_path": str(core_chain_apkg)})
    assert install.status_code == 200, install.text

    created = client.post("/sessions", json={"session_id": "ui.contract.session"})
    assert created.status_code == 200, created.text

    loaded = client.post(
        "/sessions/ui.contract.session/graph/load-installed-sample",
        json={"plugin_id": "openocean.example.core_chain", "plugin_version": "1.0.0"},
    )
    assert loaded.status_code == 200, loaded.text

    patched = client.patch(
        "/sessions/ui.contract.session/graph",
        json={
            "operations": [
                {
                    "kind": "set_graph_metadata",
                    "metadata": {
                        "name": "UI Contract E2E",
                        "version": 2,
                        "description": "FastAPI-only UI contract gate.",
                        "ui": {},
                    },
                }
            ]
        },
    )
    assert patched.status_code == 200, patched.text

    graph = client.get("/sessions/ui.contract.session/graph")
    assert graph.status_code == 200, graph.text
    assert "openocean.example.core_chain" in str(graph.json()["graph_json"])

    validate = client.post("/sessions/ui.contract.session/graph/validate")
    assert validate.status_code == 200, validate.text
    assert validate.json()["ok"] is True

    started = client.post(
        "/sessions/ui.contract.session/runs",
        json={"run_id": "ui-contract-run", "workflow_name": "UI Contract E2E"},
    )
    assert started.status_code == 200, started.text
    assert started.json()["lifecycle"] == "running"

    blocked_patch = client.patch(
        "/sessions/ui.contract.session/graph",
        json={"operations": [{"kind": "set_graph_metadata", "metadata": {"name": "blocked"}}]},
    )
    assert blocked_patch.status_code == 400
    assert blocked_patch.json()["status"]["code"] == "InvalidArgument"

    events = client.get("/runs/ui-contract-run/events?sequence=0")
    assert events.status_code == 200, events.text
    assert events.json()["run_id"] == "ui-contract-run"
    assert "next_sequence" in events.json()

    run = wait_for_run(client, "ui-contract-run")
    assert run["lifecycle"] == "completed", run

    snapshot = client.get("/runs/ui-contract-run/snapshot")
    assert snapshot.status_code == 200, snapshot.text
    assert "openocean.example.core_chain" in snapshot.json()["content"]

    report = client.get("/runs/ui-contract-run/report")
    assert report.status_code == 200, report.text
    assert "OpenOcean RunSnapshot Report" in report.json()["content"]

    bad_resume = client.post("/runs/ui-contract-run/resume", json={"run_id": "ui-contract-resume"})
    assert bad_resume.status_code == 400
    assert "paused" in bad_resume.json()["status"]["message"]
