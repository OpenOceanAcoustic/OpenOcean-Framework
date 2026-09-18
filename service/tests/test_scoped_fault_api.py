"""Scoped fault API capability, using a fresh host without model execution."""
from fastapi.testclient import TestClient
from openocean_service.main import create_app


def test_fault_queries_and_missing_owner_retry(service_config):
    app = create_app(service_config)
    try:
        with TestClient(app) as client:
            response = client.get('/ops/faults')
            assert response.status_code == 200, response.text
            assert response.json() == {'ok': True, 'faults': []}
            retry = client.post('/ops/faults/absent-owner/retry')
            assert retry.status_code >= 400
            assert client.get('/ops/faults').json()['faults'] == []
    finally:
        app.state.engine_service.adapter.close()
