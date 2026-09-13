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
