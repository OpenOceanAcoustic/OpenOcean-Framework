from __future__ import annotations

import json
import os
from dataclasses import replace
from pathlib import Path
from time import sleep, time
from zipfile import ZIP_DEFLATED, ZipFile

from fastapi.testclient import TestClient


def test_service_can_host_staged_studio_assets(service_config, tmp_path: Path) -> None:
    from openocean_service.main import create_app

    ui_root = tmp_path / "studio"
    (ui_root / "assets").mkdir(parents=True)
    (ui_root / "index.html").write_text(
        "<!doctype html><title>OpenOcean Studio RC</title>", encoding="utf-8"
    )
    (ui_root / "assets" / "studio.js").write_text(
        "console.log('studio')", encoding="utf-8"
    )

    app = create_app(replace(service_config, ui_dist_root=ui_root))
    with TestClient(app) as staged_client:
        index = staged_client.get("/")
        asset = staged_client.get("/assets/studio.js")
        contract = staged_client.get("/api/contract")

    assert index.status_code == 200
    assert "OpenOcean Studio RC" in index.text
    assert asset.status_code == 200
    assert "console.log('studio')" in asset.text
    assert contract.status_code == 200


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


def graph_pin(pin_id: str, direction: str, schema_id: str, type_id: str) -> dict:
    return {
        "id": pin_id,
        "display_name": pin_id,
        "direction": direction,
        "kind": "data",
        "schema_id": schema_id,
        "contract_version": 1,
        "type_id": type_id,
    }


def builtin_number_node(node_id: str) -> dict:
    return {
        "id": node_id,
        "manifest_node_id": "Builtin.Value.Number",
        "display_name": "Number",
        "plugin_id": "openocean.builtin",
        "plugin_version": "0.7.0",
        "abi_version": "m07",
        "contract_version": 1,
        "inputs": [],
        "outputs": [graph_pin("value", "output", "BuiltinValue", "builtin.value")],
        "metadata": {"position_x": 80, "position_y": 100, "comment": "", "ui": {}},
    }


def builtin_save_json_node(node_id: str) -> dict:
    return {
        "id": node_id,
        "manifest_node_id": "Builtin.Sink.SaveJson",
        "display_name": "Save JSON",
        "plugin_id": "openocean.builtin",
        "plugin_version": "0.7.0",
        "abi_version": "m07",
        "contract_version": 1,
        "inputs": [graph_pin("data", "input", "BuiltinValue", "builtin.value")],
        "outputs": [graph_pin("summary", "output", "BuiltinSinkSummary", "builtin.sink_summary")],
        "metadata": {"position_x": 420, "position_y": 100, "comment": "", "ui": {}},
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
    document = client.get("/sessions/py.session/blueprint")
    assert document.status_code == 200
    assert document.json()["graph_json"]["id"] == "host.py.session.graph"

    duplicate = client.post("/sessions", json={"session_id": "py.session"})
    assert duplicate.status_code == 400
    assert duplicate.json()["ok"] is False

    listed = client.get("/sessions")
    assert listed.status_code == 200
    assert listed.json()["sessions"][0]["session_id"] == "py.session"

    deleted = client.delete("/sessions/py.session")
    assert deleted.status_code == 200
    assert deleted.json()["ok"] is True


def test_official_builder_frontend_builds_canonical_generic_cli_package(
    client: TestClient, repo_root: Path
) -> None:
    executable = Path(
        os.getenv(
            "OPENOCEAN_COMMAND_MOCK_TOOL",
            str(repo_root / "runtime" / "oo_command_mock_tool.exe"),
        )
    ).resolve()
    if not executable.is_file():
        import pytest

        pytest.skip("Framework command mock tool is not configured")
    field = {
        "id": "value", "display_name": "value", "type": "json", "required": True,
        "default_value": "", "unit": "", "enum_values": [], "shape": [],
        "semantic_tags": [], "description": "", "display_order": 1,
        "group": "Inputs", "visibility": "primary", "widget": "json",
        "connectable": True, "min": None, "max": None,
    }
    spec = {
        "format": "openocean.plugin_package_spec.v1",
        "plugin": {
            "plugin_id": "openocean.test.builder_frontend",
            "name": "Builder Frontend Fixture",
            "version": "1.0.0",
            "abi_version": "openocean-stable-abi-v1",
            "runtime_requirements": [],
            "payloads": [
                {"schema_id": "builder.request.v1", "schema_version": "1",
                 "description": "request", "fields": [field]},
                {"schema_id": "builder.result.v1", "schema_version": "1",
                 "description": "result", "fields": [{**field, "id": "result"}]},
            ],
            "nodes": [{
                "display_name": "Builder Fixture", "domain_role": "Control",
                "id": "Builder.Fixture", "input_modes": ["memory"],
                "input_schemas": ["builder.request.v1"],
                "output_schemas": ["builder.result.v1"], "parameter_schemas": [],
                "provided_capabilities": [], "required_capabilities": [],
                "streaming_modes": ["none"],
            }],
        },
        "license": "Test only\n",
            "nodes": [{
                "node_id": "Builder.Fixture",
                "role": "algorithm",
                "activation_mode": "exec_action",
                "exec_outcomes": [
                    {
                        "outcome_id": "done",
                        "display_name": "Done",
                        "outcome_class": "success",
                        "terminal_allowed": True,
                    },
                    {
                        "outcome_id": "failed",
                        "display_name": "Failed",
                        "outcome_class": "failure",
                        "terminal_allowed": False,
                    },
                ],
            }],
        "execution": {
            "kind": "generic_cli", "entrypoint": "runtime/command_mock_tool.exe",
            "source_executable": str(executable), "timeout_ms": 30000,
            "max_stdout_bytes": 1048576, "max_stderr_bytes": 262144,
            "cli": {"argv_template": [], "stdin_json": True, "stdout_json": True,
                    "input_artifact_field": "", "output_file_field": ""},
        },
    }
    built = client.post("/plugins/build", json={"package_name": "builder-fixture", "package_spec": spec})
    assert built.status_code == 200, built.text
    package_path = Path(built.json()["package_path"])
    assert package_path.is_file()
    assert package_path.suffix == ".apkg"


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


def test_debug_run_creates_snapshot_parent_before_engine_start(
    client: TestClient,
    service_config,
) -> None:
    assert client.post("/sessions", json={"session_id": "debug.directory.session"}).status_code == 200
    assert client.put(
        "/sessions/debug.directory.session/graph",
        json={"graph_json": minimal_graph()},
    ).status_code == 200

    started = client.post(
        "/sessions/debug.directory.session/debug-runs",
        json={
            "run_id": "debug-directory-run",
            "debug_session_id": "debug.debug-directory-run",
            "workflow_name": "debug directory regression",
            "breakpoints": [],
            "watches": [],
        },
    )

    assert started.status_code == 200, started.text
    assert (service_config.runs_root / "debug-directory-run").is_dir()


def test_blueprint_document_survives_service_restart(service_config) -> None:
    from openocean_service.main import create_app

    graph = minimal_graph()
    graph["nodes"] = [builtin_number_node("persistent_value")]

    first_app = create_app(service_config)
    with TestClient(first_app) as first:
        assert first.post("/sessions", json={"session_id": "document.session"}).status_code == 200
        set_graph = first.put(
            "/sessions/document.session/graph",
            json={"graph_json": graph},
        )
        assert set_graph.status_code == 200, set_graph.text
        payload_patch = first.patch(
            "/sessions/document.session/graph",
            json={
                "expected_revision": 1,
                "operations": [
                    {
                        "kind": "set_node_payload_json",
                        "node_id": "persistent_value",
                        "payload_json": {"value": 9},
                    }
                ],
            },
        )
        assert payload_patch.status_code == 200, payload_patch.text
        exported = first.get("/sessions/document.session/blueprint")
        assert exported.status_code == 200, exported.text
        assert exported.json()["blueprint_document_json"]["node_payloads"]["persistent_value"]["value"] == 9

    close = getattr(first_app.state.engine_service.adapter, "close", None)
    if close is not None:
        close()

    second_app = create_app(service_config)
    with TestClient(second_app) as second:
        metadata_patch = second.patch(
            "/sessions/document.session/graph",
            json={
                "expected_revision": 2,
                "operations": [
                    {
                        "kind": "set_graph_metadata",
                        "metadata": {
                            "name": "Restored document",
                            "version": 2,
                            "description": "payload must survive host restart",
                            "ui": {},
                        },
                    }
                ],
            },
        )
        assert metadata_patch.status_code == 200, metadata_patch.text
        restored = second.get("/sessions/document.session/blueprint")
        assert restored.status_code == 200, restored.text
        document = restored.json()["blueprint_document_json"]
        assert document["revision"] == 3
        assert document["node_payloads"]["persistent_value"]["value"] == 9

    close = getattr(second_app.state.engine_service.adapter, "close", None)
    if close is not None:
        close()


def test_builtin_control_socket_sink_run_through_fastapi(
    client: TestClient,
    service_config,
) -> None:
    assert client.post("/sessions", json={"session_id": "builtin.socket.session"}).status_code == 200
    set_response = client.put(
        "/sessions/builtin.socket.session/graph",
        json={"graph_json": minimal_graph() | {"id": "py.fastapi.builtin.socket"}},
    )
    assert set_response.status_code == 200, set_response.text

    patch = client.patch(
        "/sessions/builtin.socket.session/graph",
        json={
            "operations": [
                {"kind": "add_node", "node": builtin_number_node("freq_control")},
                {"kind": "add_node", "node": builtin_save_json_node("save_json")},
                {
                    "kind": "add_edge",
                    "edge": {
                        "id": "edge_freq_to_save",
                        "from_node_id": "freq_control",
                        "from_pin_id": "value",
                        "to_node_id": "save_json",
                        "to_pin_id": "data",
                        "kind": "data",
                        "field_bindings": [
                            {
                                "target_field": "value",
                                "source": {
                                    "type": "upstream_field",
                                    "node_id": "freq_control",
                                    "field_path": "value",
                                    "value": "",
                                    "parameter_name": "",
                                },
                                "mapping": [],
                            }
                        ],
                    },
                },
                {
                    "kind": "set_node_payload_json",
                    "node_id": "freq_control",
                    "payload_json": {"value": 64.0},
                },
                {
                    "kind": "set_node_payload_json",
                    "node_id": "save_json",
                    "payload_json": {"path": "fastapi_socket_value.json"},
                },
            ]
        },
    )
    assert patch.status_code == 200, patch.text

    validate = client.post("/sessions/builtin.socket.session/graph/validate")
    assert validate.status_code == 200, validate.text
    assert validate.json()["ok"] is True

    started = client.post(
        "/sessions/builtin.socket.session/runs",
        json={"run_id": "fastapi-builtin-socket-run", "workflow_name": "FastAPI socket control smoke"},
    )
    assert started.status_code == 200, started.text
    assert started.json()["lifecycle"] == "running"

    run = wait_for_run(client, "fastapi-builtin-socket-run")
    assert run["lifecycle"] == "completed", run

    snapshot = client.get("/runs/fastapi-builtin-socket-run/snapshot")
    assert snapshot.status_code == 200, snapshot.text
    content = snapshot.json()["content"]
    assert "Builtin.Value.Number" in content
    assert "Builtin.Sink.SaveJson" in content

    saved = (
        service_config.workspace_root
        / "artifacts"
        / "fastapi-builtin-socket-run"
        / "fastapi_socket_value.json"
    )
    assert saved.is_file()
    assert '"value":64.0' in saved.read_text(encoding="utf-8")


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


def test_plugin_replace_and_uninstall_are_engine_owned(
    client: TestClient,
    core_chain_apkg: Path,
) -> None:
    installed = client.post(
        "/plugins/install",
        json={"apkg_path": str(core_chain_apkg), "mode": "reject"},
    )
    assert installed.status_code == 200, installed.text

    duplicate = client.post(
        "/plugins/install",
        json={"apkg_path": str(core_chain_apkg), "mode": "reject"},
    )
    assert duplicate.status_code == 409, duplicate.text

    replaced = client.post(
        "/plugins/install",
        json={"apkg_path": str(core_chain_apkg), "mode": "replace"},
    )
    assert replaced.status_code == 200, replaced.text
    assert replaced.json()["generation"] >= 2

    removed = client.delete("/plugins/openocean.example.core_chain/1.0.0")
    assert removed.status_code == 200, removed.text
    assert removed.json()["plugin_id"] == "openocean.example.core_chain"
    assert removed.json()["generation"] > replaced.json()["generation"]

    plugins = client.get("/plugins")
    assert plugins.status_code == 200
    assert plugins.json()["packages"] == []


def test_plugin_upload_install_uses_selected_local_apkg_directory(
    client: TestClient,
    core_chain_apkg: Path,
) -> None:
    files = []
    for path in core_chain_apkg.rglob("*"):
        if not path.is_file():
            continue
        relative = Path(core_chain_apkg.name) / path.relative_to(core_chain_apkg)
        files.append(("files", (relative.as_posix(), path.read_bytes(), "application/octet-stream")))
    uploaded = client.post("/plugins/install-upload", files=files)
    assert uploaded.status_code == 200, uploaded.text
    assert uploaded.json()["plugin_id"] == "openocean.example.core_chain"

    inspected = client.get("/plugins/openocean.example.core_chain/1.0.0/inspect")
    assert inspected.status_code == 200, inspected.text
    body = inspected.json()
    assert body["sample_payload_path"] == "samples/test_payload.json"
    assert body["sample_payload_json"]["lhs"] == 1.0
    interface = next(
        item
        for item in body["interfaces"]
        if item["schema_id"] == "openocean.core_chain.sum_request.v1"
    )
    assert '"importance":' in interface["editor_yaml"]


def test_plugin_upload_install_accepts_compressed_apkg(
    client: TestClient,
    core_chain_apkg: Path,
    tmp_path: Path,
) -> None:
    archive = tmp_path / "core-chain-compressed.apkg"
    with ZipFile(archive, "w", compression=ZIP_DEFLATED) as package:
        for path in core_chain_apkg.rglob("*"):
            if path.is_file():
                package.write(path, path.relative_to(core_chain_apkg).as_posix())

    uploaded = client.post(
        "/plugins/install-upload",
        files={"files": (archive.name, archive.read_bytes(), "application/zip")},
    )
    assert uploaded.status_code == 200, uploaded.text
    assert uploaded.json()["plugin_id"] == "openocean.example.core_chain"


def test_interactive_run_locks_graph_and_exposes_control_endpoints(
    client: TestClient,
    core_chain_apkg: Path,
) -> None:
    install = client.post("/plugins/install", json={"apkg_path": str(core_chain_apkg)})
    assert install.status_code == 200, install.text

    assert client.post("/sessions", json={"session_id": "interactive.session"}).status_code == 200
    loaded = client.post(
        "/sessions/interactive.session/graph/load-installed-sample",
        json={"plugin_id": "openocean.example.core_chain", "plugin_version": "1.0.0"},
    )
    assert loaded.status_code == 200, loaded.text

    started = client.post(
        "/sessions/interactive.session/runs",
        json={"run_id": "interactive-fastapi-run", "workflow_name": "Interactive FastAPI smoke"},
    )
    assert started.status_code == 200, started.text
    assert started.json()["lifecycle"] == "running"

    blocked_control = client.post(
        "/sessions/interactive.session/graph/socket-control",
        json={
            "target_node_id": "sample_node",
            "target_pin_id": "input",
            "target_field": "lhs",
            "control_kind": "number",
            "value": 70.0,
        },
    )
    assert blocked_control.status_code == 400
    assert "active" in blocked_control.json()["status"]["message"]

    blocked_sink = client.post(
        "/sessions/interactive.session/graph/socket-sink",
        json={
            "source_node_id": "sample_node",
            "source_pin_id": "output",
            "source_field": "result",
            "sink_kind": "save_json",
            "path": "blocked.json",
        },
    )
    assert blocked_sink.status_code == 400
    assert "active" in blocked_sink.json()["status"]["message"]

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


def test_hybrid_authoring_uses_engine_owned_flow_contract(client: TestClient) -> None:
    assert client.post("/sessions", json={"session_id": "hybrid.authoring"}).status_code == 200

    selected = client.put(
        "/sessions/hybrid.authoring/graph/execution-model",
        json={"execution_model": "hybrid_token", "expected_revision": 0},
    )
    assert selected.status_code == 200, selected.text
    document = selected.json()["blueprint_document_json"]
    assert document["graph"]["execution_model"] == "hybrid_token"

    templates = client.get("/blueprint/node-templates")
    assert templates.status_code == 200, templates.text
    flow_templates = [item for item in templates.json()["templates"] if item["category"] == "flow"]
    assert {item["flow_node_kind"] for item in flow_templates} >= {"entry", "return"}
    assert all(
        socket["socket_kind"] == "exec"
        for item in flow_templates
        for socket in item["sockets"]
        if socket["field_path"] == ""
    )

    entry = client.post(
        "/sessions/hybrid.authoring/graph/flow-nodes",
        json={"kind": "entry", "position_x": 40.0, "position_y": 80.0},
    )
    assert entry.status_code == 200, entry.text
    ret = client.post(
        "/sessions/hybrid.authoring/graph/flow-nodes",
        json={"kind": "return", "position_x": 300.0, "position_y": 80.0},
    )
    assert ret.status_code == 200, ret.text

    connected = client.post(
        "/sessions/hybrid.authoring/graph/exec-connections",
        json={
            "source_node_id": entry.json()["created_node_id"],
            "source_pin_id": "out",
            "target_node_id": ret.json()["created_node_id"],
            "target_pin_id": "in",
        },
    )
    assert connected.status_code == 200, connected.text
    edges = connected.json()["graph_json"]["edges"]
    assert edges[-1]["kind"] == "exec"


def test_hybrid_fastapi_chain_runs_installed_process_plugin_on_selected_branch(
    client: TestClient,
    core_chain_apkg: Path,
) -> None:
    installed = client.post("/plugins/install", json={"apkg_path": str(core_chain_apkg)})
    assert installed.status_code == 200, installed.text
    templates = client.get("/blueprint/node-templates").json()["templates"]
    plugin_template = next(
        item for item in templates
        if item["plugin_id"] == "openocean.example.core_chain"
        and item["manifest_node_id"] == "Example.CoreChain.Sum"
    )
    assert plugin_template["package_execution_kind"] == "native_worker"
    assert {socket["pin_id"] for socket in plugin_template["sockets"]
            if socket["socket_kind"] == "exec"} >= {"in", "done", "failed"}
    failure_socket = next(
        socket for socket in plugin_template["sockets"]
        if socket["pin_id"] == "failed"
    )
    assert failure_socket["outcome_class"] == "failure"
    assert failure_socket["default_route"] == "graph_failed"

    session_id = "hybrid.process.e2e"
    assert client.post("/sessions", json={"session_id": session_id}).status_code == 200
    selected = client.put(
        f"/sessions/{session_id}/graph/execution-model",
        json={"execution_model": "hybrid_token", "expected_revision": 0},
    )
    assert selected.status_code == 200, selected.text

    def flow(kind: str) -> str:
        response = client.post(
            f"/sessions/{session_id}/graph/flow-nodes", json={"kind": kind}
        )
        assert response.status_code == 200, response.text
        return response.json()["created_node_id"]

    entry = flow("entry")
    branch = flow("branch")
    then_return = flow("return")
    else_return = flow("return")
    action_response = client.post(
        f"/sessions/{session_id}/graph/nodes",
        json={"template_id": plugin_template["node_template_id"]},
    )
    assert action_response.status_code == 200, action_response.text
    action = action_response.json()["created_node_id"]

    for field, value in (("lhs", 9), ("rhs", 1)):
        updated = client.put(
            f"/sessions/{session_id}/graph/nodes/{action}/fields",
            json={"pin_id": "input", "field_path": field, "value": value},
        )
        assert updated.status_code == 200, updated.text
    condition = client.put(
        f"/sessions/{session_id}/graph/nodes/{branch}/fields",
        json={"pin_id": "condition", "field_path": "value", "value": True},
    )
    assert condition.status_code == 200, condition.text

    def connect(source: str, source_pin: str, target: str, target_pin: str) -> None:
        response = client.post(
            f"/sessions/{session_id}/graph/exec-connections",
            json={
                "source_node_id": source,
                "source_pin_id": source_pin,
                "target_node_id": target,
                "target_pin_id": target_pin,
            },
        )
        assert response.status_code == 200, response.text

    connect(entry, "out", action, "in")
    connect(action, "done", branch, "in")
    connect(branch, "then", then_return, "in")
    connect(branch, "else", else_return, "in")

    validated = client.post(f"/sessions/{session_id}/graph/validate")
    assert validated.status_code == 200, validated.text
    assert validated.json()["ok"] is True, json.dumps(validated.json(), indent=2)
    started = client.post(
        f"/sessions/{session_id}/runs",
        json={"run_id": "hybrid-process-e2e-run", "workflow_name": "Hybrid process E2E"},
    )
    assert started.status_code == 200, started.text
    completed = wait_for_run(client, "hybrid-process-e2e-run")
    assert completed["lifecycle"] == "completed", json.dumps(completed, indent=2)

    snapshot_response = client.get("/runs/hybrid-process-e2e-run/snapshot")
    assert snapshot_response.status_code == 200, snapshot_response.text
    snapshot = json.loads(snapshot_response.json()["content"])
    records = {item["node_id"]: item for item in snapshot["nodes"]}
    assert records[action]["completed"] is True
    assert records[then_return]["completed"] is True
    assert records[else_return]["skipped_by_control"] is True
    assert snapshot["attributes"]["execution_model"] == "hybrid_token"


def test_interactive_cancel_request_is_forwarded_to_host(
    client: TestClient,
    core_chain_apkg: Path,
) -> None:
    assert client.post("/plugins/install", json={"apkg_path": str(core_chain_apkg)}).status_code == 200
    assert client.post("/sessions", json={"session_id": "cancel.session"}).status_code == 200
    loaded = client.post(
        "/sessions/cancel.session/graph/load-installed-sample",
        json={"plugin_id": "openocean.example.core_chain", "plugin_version": "1.0.0"},
    )
    assert loaded.status_code == 200, loaded.text

    started = client.post(
        "/sessions/cancel.session/runs",
        json={"run_id": "interactive-cancel-run", "workflow_name": "Interactive cancel smoke"},
    )
    assert started.status_code == 200, started.text

    cancelled = client.post("/runs/interactive-cancel-run/cancel")
    assert cancelled.status_code == 200, cancelled.text
    # Request acceptance may precede the host's cancellation/drain acknowledgement.
    assert cancelled.json()["lifecycle"] in {"running", "pausing", "paused", "cancelled", "completed", "failed"}

    run = wait_for_run(client, "interactive-cancel-run")
    assert run["lifecycle"] in {"cancelled", "completed", "failed"}, run


def test_typed_project_asset_lifecycle_stays_on_engine_transactions(
    client: TestClient,
    tmp_path: Path,
) -> None:
    created_project = client.post(
        "/projects",
        json={"project_root": str(tmp_path / "typed-project"), "name": "typed"},
    )
    assert created_project.status_code == 200, created_project.text
    project_id = created_project.json()["project"]["project_id"]
    asset_id = "55555555-5555-4555-8555-555555555555"
    language = {
        "callable": {
            "kind": "procedure",
            "signature_id": "fastapi.typed.fn",
            "version": 1,
            "parameters": [],
        },
        "state_cells": [],
        "interface_methods": [],
        "interface_bindings": [],
    }
    created = client.post(
        f"/projects/{project_id}/assets",
        json={
            "asset_id": asset_id,
            "asset_type": "function_blueprint",
            "display_name": "Function",
            "language": language,
            "expected_sequence": 0,
        },
    )
    assert created.status_code == 200, created.text

    loaded = client.get(f"/projects/{project_id}/assets/{asset_id}")
    assert loaded.status_code == 200, loaded.text
    assert loaded.json()["asset"]["asset_id"] == asset_id

    renamed = client.patch(
        f"/projects/{project_id}/assets/{asset_id}",
        json={
            "display_name": "Renamed",
            "relative_path": "Assets/Blueprints/renamed.oobp.json",
            "expected_revision": 0,
        },
    )
    assert renamed.status_code == 200, renamed.text

    stale = client.patch(
        f"/projects/{project_id}/assets/{asset_id}",
        json={
            "display_name": "Stale",
            "relative_path": "Assets/Blueprints/stale.oobp.json",
            "expected_revision": 99,
        },
    )
    assert stale.status_code == 409, stale.text

    language["callable"]["version"] = 2
    updated = client.put(
        f"/projects/{project_id}/assets/{asset_id}/language",
        json={"language": language, "expected_revision": 0},
    )
    assert updated.status_code == 200, updated.text

    templates = client.get(f"/projects/{project_id}/node-templates")
    assert templates.status_code == 200, templates.text
    assert any(
        item.get("target_asset_id") == asset_id
        for item in templates.json()["templates"]
    ), templates.json()

    deleted = client.request(
        "DELETE",
        f"/projects/{project_id}/assets/{asset_id}?expected_revision=0",
        json={"author": "test"},
    )
    assert deleted.status_code == 200, deleted.text
    restored = client.post(
        f"/projects/{project_id}/assets/{asset_id}/restore",
        json={"author": "test"},
    )
    assert restored.status_code == 200, restored.text
    reloaded = client.get(f"/projects/{project_id}/assets/{asset_id}")
    assert reloaded.status_code == 200, reloaded.text
    assert reloaded.json()["asset"]["display_name"] == "Renamed"


def test_explicit_plugin_reference_update_uses_native_revision_and_preserves_node(client, core_chain_apkg: Path) -> None:
    response = client.post("/plugins/install", json={"apkg_path": str(core_chain_apkg)})
    assert response.status_code == 200, response.text
    assert client.post("/sessions", json={"session_id": "parent.reference"}).status_code == 200
    template = next(item for item in client.get("/blueprint/node-templates").json()["templates"]
                    if item["plugin_id"] == "openocean.example.core_chain")
    created = client.post("/sessions/parent.reference/graph/nodes", json={"template_id": template["node_template_id"]})
    assert created.status_code == 200, created.text
    node_id = created.json()["created_node_id"]
    revision = created.json()["graph_revision"]
    endpoint = f"/sessions/parent.reference/graph/nodes/{node_id}/plugin-reference"
    stale = client.put(endpoint, json={"template_id": template["node_template_id"], "expected_revision": revision - 1})
    assert stale.status_code == 409, stale.text
    updated = client.put(endpoint, json={"template_id": template["node_template_id"], "expected_revision": revision})
    assert updated.status_code == 200, updated.text
    assert updated.json()["updated_node_id"] == node_id
    assert updated.json()["created_node_id"] == ""
    assert len(updated.json()["graph_json"]["nodes"]) == 1


def test_session_edit_and_validation_are_atomic_without_blocking_other_sessions(client, monkeypatch):
    from concurrent.futures import ThreadPoolExecutor, TimeoutError
    from threading import Event
    import pytest

    service = client.app.state.engine_service
    service.create_session("editing")
    service.create_session("independent")
    service.set_graph_execution_model("editing", "hybrid_token")
    host_mutated = Event()
    release_persist = Event()
    validate_started = Event()
    original_save = service.host_documents._save_graph_mutation

    def delayed_save(record, command):
        if record.session_id == "editing":
            host_mutated.set()
            assert release_persist.wait(5)
        return original_save(record, command)

    def validate_editing():
        validate_started.set()
        return service.validate_graph("editing")

    monkeypatch.setattr(service.host_documents, "_save_graph_mutation", delayed_save)
    with ThreadPoolExecutor(max_workers=3) as pool:
        mutation = pool.submit(service.create_flow_node, "editing", "entry", 0, 0)
        try:
            assert host_mutated.wait(5)
            validation = pool.submit(validate_editing)
            assert validate_started.wait(5)
            independent = pool.submit(service.validate_graph, "independent")
            independent.result(timeout=3)
            with pytest.raises(TimeoutError):
                validation.result(timeout=0.1)
        finally:
            release_persist.set()
        edited = mutation.result(timeout=5)
        result = validation.result(timeout=5)
    assert result["ok"]
    document = service.get_graph("editing")
    assert len(document["graph"]["nodes"]) == 1
    assert document["graph"]["nodes"][0]["id"] == edited["created_node_id"]


def test_unknown_socket_kinds_cannot_mutate_graph(client: TestClient) -> None:
    assert client.post("/sessions", json={"session_id": "invalid-kind"}).status_code == 200
    before = client.get("/sessions/invalid-kind/graph").json()
    for endpoint, body in (
        ("socket-sink", {"source_node_id": "missing", "source_pin_id": "output", "sink_kind": "inspect"}),
        ("socket-control", {"target_node_id": "missing", "target_pin_id": "input", "control_kind": "numeric"}),
    ):
        response = client.post(f"/sessions/invalid-kind/graph/{endpoint}", json=body)
        assert response.status_code == 422, response.text
    assert client.get("/sessions/invalid-kind/graph").json() == before
