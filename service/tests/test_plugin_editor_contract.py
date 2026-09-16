from types import SimpleNamespace
from unittest.mock import Mock

from fastapi import FastAPI
from fastapi.testclient import TestClient

from openocean_service.routers.plugins import router
from openocean_service.services.engine.plugins import PluginsService


def test_plugin_editor_route_restores_http_success_envelope() -> None:
    host_documents = Mock()
    host_documents._host_command.return_value = {
        "plugin_id": "example.plugin",
        "plugin_version": "1.0.0",
        "install_root": "/plugin-store/example.plugin/1.0.0",
        "package_json": {},
        "manifest_json": {},
        "interfaces": [],
    }
    plugins = PluginsService(adapter=Mock(), config=Mock(), host_documents=host_documents)
    app = FastAPI()
    app.state.engine_service = SimpleNamespace(plugins=plugins)
    app.include_router(router)

    with TestClient(app, raise_server_exceptions=False) as client:
        response = client.get("/plugins/example.plugin/1.0.0/editor")

    assert response.status_code == 200, response.text
    assert response.json()["ok"] is True
    host_documents._host_command.assert_called_once_with(
        {
            "command": "plugin_editor_description",
            "plugin_id": "example.plugin",
            "plugin_version": "1.0.0",
        }
    )
