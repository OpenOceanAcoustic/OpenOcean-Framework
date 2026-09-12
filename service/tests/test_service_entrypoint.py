from __future__ import annotations

import time
from pathlib import Path

import pytest

from openocean_service import __main__ as service_main


def test_service_entrypoint_binds_only_to_loopback(monkeypatch: pytest.MonkeyPatch) -> None:
    captured: dict = {}

    def fake_run(app: object, **options: object) -> None:
        captured["app"] = app
        captured.update(options)

    monkeypatch.setattr(service_main.uvicorn, "run", fake_run)
    assert service_main.main(["--port", "9876", "--log-level", "warning"]) == 0
    assert captured["host"] == "127.0.0.1"
    assert captured["port"] == 9876
    assert captured["log_level"] == "warning"


def test_service_entrypoint_reports_product_version(capsys: pytest.CaptureFixture[str]) -> None:
    assert service_main.main(["--version"]) == 0
    assert capsys.readouterr().out.strip() == "openocean_service 0.0.1-alpha.1"


def test_service_entrypoint_honors_shutdown_file(
    monkeypatch: pytest.MonkeyPatch,
    tmp_path: Path,
) -> None:
    shutdown_file = tmp_path / "service.stop"
    shutdown_file.write_text("stop", encoding="utf-8")
    captured: dict[str, object] = {}

    class FakeConfig:
        def __init__(self, app: object, **options: object) -> None:
            captured["app"] = app
            captured.update(options)

    class FakeServer:
        def __init__(self, config: object) -> None:
            captured["config"] = config
            self.should_exit = False

        def run(self) -> None:
            deadline = time.monotonic() + 1.0
            while not self.should_exit and time.monotonic() < deadline:
                time.sleep(0.01)
            captured["stopped"] = self.should_exit

    monkeypatch.setattr(service_main.uvicorn, "Config", FakeConfig)
    monkeypatch.setattr(service_main.uvicorn, "Server", FakeServer)

    assert service_main.main([
        "--port", "9877", "--log-level", "error",
        "--shutdown-file", str(shutdown_file),
    ]) == 0
    assert captured["host"] == "127.0.0.1"
    assert captured["port"] == 9877
    assert captured["log_level"] == "error"
    assert captured["stopped"] is True
