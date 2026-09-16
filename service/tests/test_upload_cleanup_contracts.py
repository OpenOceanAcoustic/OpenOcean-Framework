from unittest.mock import Mock

import pytest

from openocean_service.services.engine.plugins import PluginsService


def plugin_service(config):
    return PluginsService(adapter=Mock(), config=config, host_documents=Mock())


def test_staging_cleanup_keeps_accepted_receipt_and_diagnostic(service_config, monkeypatch, caplog):
    service = plugin_service(service_config)
    package = service_config.workspace_root / "incoming.apkg"
    package.parent.mkdir(parents=True, exist_ok=True)
    package.mkdir()
    service.install_plugin = Mock(return_value={"ok": True, "plugin_id": "generic"})
    monkeypatch.setattr("openocean_service.services.engine.plugins.shutil.rmtree", Mock(side_effect=OSError("busy")))
    result = service.install_uploaded_apkg(package)
    assert result["ok"] is True
    assert result["cleanup_warnings"][0]["code"] == "UploadCleanupFailed"
    assert "busy" in caplog.text
    assert len(list(service_config.uploads_root.glob("staged-*.apkg"))) == 1
    service.install_plugin.assert_called_once()


def test_cleanup_cannot_replace_original_install_failure(service_config, monkeypatch):
    service = plugin_service(service_config)
    package = service_config.workspace_root / "incoming.apkg"
    package.parent.mkdir(parents=True, exist_ok=True)
    package.mkdir()
    failure = ValueError("invalid plugin")
    service.install_plugin = Mock(side_effect=failure)
    monkeypatch.setattr("openocean_service.services.engine.plugins.shutil.rmtree", Mock(side_effect=OSError("busy")))
    with pytest.raises(ValueError) as caught:
        service.install_uploaded_apkg(package)
    assert caught.value is failure
    assert any("busy" in note for note in failure.__notes__)


def test_cleanup_is_idempotent_and_cannot_remove_upload_root(service_config):
    service = plugin_service(service_config)
    root = service.prepare_upload_root()
    root.mkdir(parents=True)
    assert service.cleanup_upload_root(root) is None
    assert service.cleanup_upload_root(root) is None
    assert service.cleanup_upload_root(service_config.uploads_root)["code"] == "UploadCleanupFailed"
    assert service_config.uploads_root.exists()


@pytest.mark.parametrize("files", [
    [("files", ("one.apkg", b"123456789"))],
    [("files", ("one.apkg", b"12345678")), ("files", ("two.apkg", b"12345678"))],
])
def test_multipart_budget_rejects_before_install_and_closes_parser_spools(files, monkeypatch):
    from types import SimpleNamespace
    from fastapi import FastAPI
    from fastapi.testclient import TestClient
    import starlette.formparsers as parser_module
    from openocean_service.routers.plugins import router

    spools = []
    original = parser_module.SpooledTemporaryFile

    def spool(*args, **kwargs):
        result = original(*args, **kwargs)
        spools.append(result)
        return result

    monkeypatch.setattr(parser_module, "SpooledTemporaryFile", spool)
    service = Mock()
    service.config = SimpleNamespace(performance=SimpleNamespace(
        upload_file_count=2, upload_file_bytes=8, upload_total_bytes=12))
    app = FastAPI()
    app.state.engine_service = service
    app.include_router(router)
    with TestClient(app) as client:
        response = client.post("/plugins/install-upload", files=files)
    assert response.status_code == 413
    service.prepare_upload_root.assert_not_called()
    service.install_uploaded_apkg.assert_not_called()
    assert spools and all(file.closed for file in spools)


def test_small_multipart_upload_reaches_install_and_releases_staging(tmp_path):
    import shutil
    from types import SimpleNamespace
    from fastapi import FastAPI
    from fastapi.testclient import TestClient
    from openocean_service.routers.plugins import router

    root = tmp_path / "upload-example"
    service = Mock()
    service.config = SimpleNamespace(performance=SimpleNamespace(
        upload_file_count=2, upload_file_bytes=8, upload_total_bytes=12))
    service.prepare_upload_root.return_value = root
    service.install_uploaded_apkg.side_effect = lambda path: {
        "ok": path.read_bytes() == b"small", "plugin_id": "generic", "plugin_version": "1.0.0"}
    service.cleanup_upload_root.side_effect = lambda path: shutil.rmtree(path)
    app = FastAPI()
    app.state.engine_service = service
    app.include_router(router)
    with TestClient(app) as client:
        response = client.post("/plugins/install-upload", files={"files": ("example.apkg", b"small")})
    assert response.status_code == 200
    assert response.json()["ok"] is True
    service.install_uploaded_apkg.assert_called_once()
    assert not root.exists()
