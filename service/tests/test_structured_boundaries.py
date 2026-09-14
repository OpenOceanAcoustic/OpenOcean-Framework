"""Structured interface regressions. Authored for the refactor; execution deferred."""
import json
import pytest
from openocean_service.models.graphs import SetGraphRequest, UpdateNodeFieldRequest
from openocean_service.models.structured import object_copy, parse_json
from openocean_service.state.memory_store import FileBackedStateStore, SessionRecord
from openocean_service.services.engine.host_documents import HostDocumentsService


def test_legacy_document_only_decodes_at_request_boundary():
    request = SetGraphRequest.model_validate({"graph_json": '{"id":"true"}'})
    assert request.graph == {"id": "true"}
    with pytest.raises(ValueError):
        SetGraphRequest.model_validate({"graph": {}, "graph_json": "{}"})
    with pytest.raises(ValueError):
        SetGraphRequest.model_validate({"graph": "{}"})


def test_field_paths_preserve_literal_keys_indices_and_string_values():
    request = UpdateNodeFieldRequest(pin_id="x::y", path=["a.b", 0, "value"], value="true")
    assert request.path == ["a.b", 0, "value"]
    assert request.value == "true"
    assert UpdateNodeFieldRequest.model_validate({"pin_id": "x", "field_path": "a.b", "value": 1}).path == ["a", "b"]
    for path in [[True], [-1], [""], [9007199254740992]]:
        with pytest.raises(ValueError):
            UpdateNodeFieldRequest(pin_id="x", path=path, value=1)
    with pytest.raises(ValueError):
        UpdateNodeFieldRequest.model_validate({"pin_id": "x", "path": ["a.b"], "field_path": "a.b", "value": 1})


def test_json_duplicate_nonfinite_and_depth_fail_and_copies_are_owned():
    for text in ['{"a":1,"a":2}', '{"v":NaN}', '[' * 66 + '0' + ']' * 66]:
        with pytest.raises(ValueError):
            parse_json(text)
    source = {"node_payloads": {"x": {"value": "{broken"}}}
    snapshot = object_copy(source)
    source["node_payloads"]["x"]["value"] = "changed"
    assert snapshot["node_payloads"]["x"]["value"] == "{broken"


def test_versioned_session_migration_is_atomic(service_config, monkeypatch):
    store = FileBackedStateStore(service_config)
    record = store.create_session("legacy.state")
    path = store._session_path(record.session_id)
    old = {"session_id": record.session_id, "graph_json": '{"id":"legacy"}', "blueprint_document_json": "{}"}
    path.write_text(json.dumps(old), encoding="utf-8")
    migrated = store.get_session(record.session_id)
    assert migrated.graph == {"id": "legacy"}
    assert json.loads(path.read_text())["state_version"] == 2
    old["graph_json"] = '{broken'
    original = json.dumps(old)
    path.write_text(original, encoding="utf-8")
    with pytest.raises(ValueError):
        store.get_session(record.session_id)
    assert path.read_text() == original
    old["graph_json"] = '{}'
    original = json.dumps(old)
    path.write_text(original, encoding="utf-8")
    monkeypatch.setattr(store, "_write_json", lambda *_: (_ for _ in ()).throw(OSError("commit failed")))
    with pytest.raises(OSError):
        store.get_session(record.session_id)
    assert path.read_text() == original


def test_serialized_snapshot_does_not_alias_live_session():
    record = SessionRecord("owned", graph={"nodes": [{"id": "a"}]})
    snapshot = record.to_json()
    snapshot["graph"]["nodes"][0]["id"] = "modified"
    assert record.graph["nodes"][0]["id"] == "a"


def test_capability_negotiation_refuses_before_mutation():
    class Adapter:
        def __init__(self): self.calls = []
        def command(self, command):
            self.calls.append(command)
            return {"ok": True, "capabilities": []}
    adapter = Adapter()
    service = HostDocumentsService(adapter=adapter, store=None)
    with pytest.raises(ValueError):
        service._host_command({"command": "set_graph_json", "graph": {}})
    assert adapter.calls == [{"command": "probe"}]


def test_http_boundary_rejects_duplicate_members_before_route_execution():
    from fastapi import FastAPI, APIRouter
    from fastapi.testclient import TestClient
    from openocean_service.services.request_boundary import StructuredJsonRoute
    app = FastAPI()
    router = APIRouter(route_class=StructuredJsonRoute)
    calls = []
    @router.post("/value")
    def receive(value: dict):
        calls.append(value)
        return value
    app.include_router(router)
    with TestClient(app) as client:
        response = client.post("/value", content='{"a":1,"a":2}', headers={"content-type":"application/json"})
        assert response.status_code == 400
        assert calls == []
        response = client.post("/value", json={"a": "{broken"})
        assert response.json() == {"a": "{broken"}


def test_template_identity_is_structured_and_legacy_selection_is_explicit():
    from openocean_service.models.graphs import CreateNodeFromTemplateRequest
    reference = {"plugin_id": "provider@literal", "plugin_version": "1.0.0", "manifest_node_id": "node::literal"}
    request = CreateNodeFromTemplateRequest(template=reference)
    assert request.template.plugin_id == "provider@literal"
    with pytest.raises(ValueError):
        CreateNodeFromTemplateRequest(template=reference, template_id="legacy")
    assert CreateNodeFromTemplateRequest(template_id="legacy").template is None


def test_numeric_tokens_cannot_underflow_or_exceed_portable_integer_range():
    from openocean_service.models.structured import copy_json
    for text in ['1e-999', '1e999', '18446744073709551616', '-9223372036854775809']:
        with pytest.raises(ValueError):
            parse_json(text)
    assert parse_json('18446744073709551615') == 18446744073709551615
    assert parse_json('0e-999') == 0.0
    with pytest.raises(ValueError):
        copy_json({'value': 2**64})
    with pytest.raises(ValueError):
        copy_json({'invalid': '\ud800'})


def test_semantic_copy_detects_cycles_and_counts_utf8_bytes(monkeypatch):
    from openocean_service.models import structured
    cycle = []
    cycle.append(cycle)
    with pytest.raises(ValueError, match='cyclic'):
        structured.copy_json(cycle)
    shared = {'value': 1}
    owned = structured.copy_json([shared, shared])
    assert owned[0] == owned[1]
    assert owned[0] is not owned[1]
    monkeypatch.setattr(structured, 'MAX_JSON_BYTES', 12)
    with pytest.raises(ValueError, match='byte budget'):
        structured.copy_json({'value': '海洋'})
