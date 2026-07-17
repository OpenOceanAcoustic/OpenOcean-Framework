from __future__ import annotations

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
