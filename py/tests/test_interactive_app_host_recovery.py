from __future__ import annotations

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
        "framework_version": "0.0.1-alpha.1",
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
