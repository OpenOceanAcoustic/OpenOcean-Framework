from __future__ import annotations

import json
import subprocess

import pytest

from openocean_service.adapters.app_host import AppHostError
from openocean_service.adapters.interactive_app_host import (
    InteractiveAppHostAdapter,
    validate_app_host_contract,
)


def _valid_contract() -> dict:
    return {
        "format": "openocean.app_host.control_contract",
        "format_version": 1,
        "contract_version": "openocean.app_host.control.v1",
        "transport": "ndjson_stdio",
        "framework_version": "0.0.2-alpha.1",
        "commands": [{"name": "ping"}],
    }


@pytest.mark.parametrize(
    ("field", "value"),
    [
        ("format", "other.contract"),
        ("format_version", 2),
        ("contract_version", "openocean.app_host.control.v2"),
        ("transport", "http"),
        ("commands", []),
    ],
)
def test_app_host_contract_validation_rejects_incompatible_hosts(field, value) -> None:
    contract = _valid_contract()
    contract[field] = value

    with pytest.raises(AppHostError) as exc_info:
        validate_app_host_contract(contract)

    assert exc_info.value.status["code"] == "FailedPrecondition"
    assert exc_info.value.status["field_path"].startswith("app_host.contract")


def test_interactive_adapter_restarts_after_unexpected_host_exit(service_config) -> None:
    adapter = InteractiveAppHostAdapter(service_config)
    try:
        first = adapter.command({"command": "ping"})
        assert first["mode"] == "interactive"
        assert adapter.app_host_contract["format"] == "openocean.app_host.control_contract"
        assert adapter.app_host_contract["contract_version"] == "openocean.app_host.control.v1"

        process = adapter._process
        assert process is not None
        first_pid = process.pid
        process.kill()
        process.wait(timeout=5.0)

        recovered = adapter.command({"command": "ping"})
        assert recovered["mode"] == "interactive"
        assert adapter._process is not None
        assert adapter._process.pid != first_pid
    finally:
        adapter.close()


def test_native_interactive_host_rejects_malformed_fields_and_keeps_same_session(service_config) -> None:
    requests = [
        {"id": 7, "command": "ping"},
        {"id": "bad-command", "command": []},
        {"id": "create", "command": "create_session", "session_id": "survivor"},
        {"id": "bad-field", "command": "export_graph", "session_id": {}},
        {"id": "ping", "command": "ping"},
        {"id": "list", "command": "list_sessions"},
        {"id": "bad-sink", "command": "create_sink_for_socket", "session_id": "survivor", "sink_kind": "inspect"},
        {"id": "bad-control", "command": "create_value_control_for_socket", "session_id": "survivor", "control_kind": "numeric"},
        {"id": "bad-path", "command": "create_sink_for_socket", "session_id": "survivor", "path": {}},
        {"id": "exit", "command": "shutdown"},
    ]
    completed = subprocess.run(
        [str(service_config.app_host_path), "interactive", "--workspace", str(service_config.workspace_root),
         "--plugin-store", str(service_config.plugin_store_root)],
        input="".join(json.dumps(request) + "\n" for request in requests),
        text=True, encoding="utf-8", capture_output=True, timeout=15, check=False,
    )
    assert completed.returncode == 0, completed.stderr
    responses = [json.loads(line) for line in completed.stdout.splitlines() if line.startswith("{")]
    assert len(responses) == len(requests)
    assert not responses[0]["ok"]
    assert not responses[1]["ok"]
    assert responses[2]["ok"]
    assert not responses[3]["ok"]
    assert responses[4]["ok"]
    assert responses[5]["ok"]
    assert "survivor" in json.dumps(responses[5])

    for response, field in zip(responses[6:9], ("sink_kind", "control_kind", "path")):
        assert not response["ok"]
        assert response["status"]["field_path"] == field
    assert responses[9]["ok"]


@pytest.mark.parametrize("lost_status", [
    {"code": "FileNotFound", "message": "run not found", "field_path": "run_id"},
    {"code": "InvalidArgument", "message": "run does not exist: lost-run", "field_path": "run_id"},
    {"code": "IoError", "message": "host exited", "field_path": "app_host.stdout"},
])
def test_lost_host_run_is_failed_without_silent_replay(service_config, lost_status) -> None:
    from openocean_service.services.engine_service import EngineService
    from openocean_service.adapters.app_host import AppHostError

    class LostHost:
        def __init__(self):
            self.commands = []
        def command(self, payload):
            self.commands.append(payload["command"])
            raise AppHostError("run lost after restart", status=lost_status)

    host = LostHost()
    service = EngineService(service_config, adapter=host)
    session = service.store.create_session("lost-host")
    run = service.store.create_run("lost-run", session.session_id)
    run.lifecycle = "running"
    session.active_run_id = run.run_id
    service.store.save_session(session)
    service.store.save_run(run)
    observed = service.get_run(run.run_id)
    assert observed.lifecycle == "running"
    assert observed.needs_reconciliation
    assert observed.observation_error == lost_status
    assert host.commands == ["probe"]
    assert service.store.get_session(session.session_id).active_run_id == run.run_id


def test_cancel_remains_active_until_host_acknowledges_terminal_state(service_config) -> None:
    from openocean_service.services.engine_service import EngineService

    class CancellingHost:
        def __init__(self):
            self.lifecycle = "running"
            self.commands = []

        def command(self, payload):
            self.commands.append(payload["command"])
            if payload["command"] == "probe":
                return {"capabilities": ["structured_documents.v1", "field_path_segments.v1"]}
            if payload["command"] == "request_cancel":
                return {"ok": True}
            assert payload["command"] == "run_status"
            return {"result": {"lifecycle": self.lifecycle}, "run_ok": False}

    host = CancellingHost()
    service = EngineService(service_config, adapter=host)
    session = service.store.create_session("cancel-ack")
    run = service.store.create_run("cancel-ack-run", session.session_id)
    session.active_run_id = run.run_id
    service.store.save_session(session)
    assert service.request_cancel(run.run_id).lifecycle == "running"
    assert service.store.get_session(session.session_id).active_run_id == run.run_id
    host.lifecycle = "cancelled"
    assert service.get_run(run.run_id).lifecycle == "cancelled"
    assert service.store.get_session(session.session_id).active_run_id == ""
    assert host.commands == ["probe", "request_cancel", "run_status", "run_status"]
    # A previously captured running record must not overwrite terminal history.
    assert service._sync_run_status(run).lifecycle == "cancelled"
    assert host.commands == ["probe", "request_cancel", "run_status", "run_status", "run_status"]


def test_old_paused_run_cannot_take_new_runs_session_binding(service_config) -> None:
    from openocean_service.services.engine_service import EngineService

    service = EngineService(service_config, adapter=object())
    session = service.store.create_session("new-owner")
    old = service.store.create_run("old-paused", session.session_id)
    old.lifecycle = "paused"
    session.lifecycle = "running"
    session.active_run_id = "new-run"
    service.store.save_session(session)
    service._sync_session_after_run(old)
    current = service.store.get_session(session.session_id)
    assert current.active_run_id == "new-run"
    assert current.lifecycle == "running"


def test_probe_preserves_success_after_command_envelope_is_unwrapped(service_config, monkeypatch):
    adapter = InteractiveAppHostAdapter(service_config)
    payload = {"packages": [{"plugin_id": "demo"}], "package_count": 1}
    monkeypatch.setattr(adapter, "command", lambda request: payload)
    assert adapter.probe() == {"ok": True, **payload}
    assert "ok" not in payload


def test_probe_does_not_turn_command_failure_into_success(service_config, monkeypatch):
    adapter = InteractiveAppHostAdapter(service_config)
    def fail(request):
        raise AppHostError("host failed", status={"code": "Internal"})
    monkeypatch.setattr(adapter, "command", fail)
    with pytest.raises(AppHostError):
        adapter.probe()
