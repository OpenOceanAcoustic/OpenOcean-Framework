"""Read-only catalog isolation and explicit refresh, using an empty model store."""
import json
from fastapi.testclient import TestClient
from openocean_service.main import create_app


def test_catalog_returns_bad_entry_diagnostics_and_refreshes_explicitly(service_config):
    service_config.plugin_store_root.mkdir(parents=True)
    registry = service_config.plugin_store_root / 'registry.json'
    registry.write_text(json.dumps({'format': 'openocean.plugin_store.v1', 'packages': [
        {'plugin_id': 'missing.package', 'plugin_version': '1.0.0', 'package_digest': 'bad', 'install_root': 'missing'}]}))
    app = create_app(service_config)
    try:
        with TestClient(app) as client:
            response = client.get('/plugins/catalog')
            assert response.status_code == 200, response.text
            first = response.json()
            assert first['packages'] == []
            assert first['diagnostics'][0]['plugin_id'] == 'missing.package'
            registry.write_text(json.dumps({'format': 'openocean.plugin_store.v1', 'packages': []}))
            assert client.get('/plugins/catalog').json()['identity'] == first['identity']
            refreshed = client.post('/plugins/catalog/refresh')
            assert refreshed.status_code == 200, refreshed.text
            assert refreshed.json()['diagnostics'] == []
            assert refreshed.json()['identity'] != first['identity']
    finally:
        app.state.engine_service.adapter.close()
