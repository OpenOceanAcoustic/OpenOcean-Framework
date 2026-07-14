from __future__ import annotations

from openocean_service.adapters.interactive_app_host import InteractiveAppHostAdapter


def test_interactive_adapter_restarts_after_unexpected_host_exit(service_config) -> None:
    adapter = InteractiveAppHostAdapter(service_config)
    try:
        first = adapter.command({"command": "ping"})
        assert first["mode"] == "interactive"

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
