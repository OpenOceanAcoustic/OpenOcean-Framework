"""Domain interface regressions. Authored; execution deferred by the user."""
import pytest
from pydantic import ValidationError
from openocean_service.models.graphs import (
    BlueprintNodeTemplate, ConnectCompatibleFieldsRequest, GraphMutationResponse,
)


def test_contract_socket_metadata_survives_service_serialization():
    template = BlueprintNodeTemplate.model_validate({
        "node_template_id": "model", "manifest_node_id": "model", "display_name": "Model",
        "plugin_id": "model", "plugin_version": "1.0.0", "abi_version": "v1",
        "sockets": [{"socket_id": "env::", "node_template_id": "model", "pin_id": "env",
                     "field_path": "", "direction": "input", "schema_id": "marine.water",
                     "schema_version": "1.0.0", "role": "environment", "type_id": "marine.water.payload",
                     "value_type": "object"},
                    {"socket_id": "parameters::iterations", "node_template_id": "model",
                     "pin_id": "parameters", "field_path": "iterations", "direction": "input",
                     "schema_id": "private.options", "type_id": "private.options.payload", "value_type": "int64",
                     "socket_kind": "parameter", "connectable": False, "min": 1, "max": 100}],
    })
    serialized = template.model_dump()
    assert serialized["sockets"][0]["schema_version"] == "1.0.0"
    assert serialized["sockets"][0]["field_path"] == ""
    assert serialized["sockets"][1]["socket_kind"] == "parameter"
    assert serialized["sockets"][1]["max"] == 100


def test_connection_analysis_and_selection_round_trip():
    choice = {"source_pin_id": "water", "source_field": "", "target_pin_id": "environment",
              "target_field": "", "status": "ambiguous"}
    response = GraphMutationResponse.model_validate({
        "session_id": "s", "graph_revision": 3, "created_node_id": "", "created_edge_id": "",
        "graph_json": {}, "connection_candidates": [choice],
    })
    request = ConnectCompatibleFieldsRequest.model_validate({
        "source_node_id": "provider", "target_node_id": "model", "expected_revision": 3,
        "selected_connections": response.model_dump()["connection_candidates"],
    })
    assert request.model_dump()["selected_connections"] == [{
        "source_pin_id": "water", "source_path": [], "target_pin_id": "environment",
        "target_path": [], "status": "ambiguous",
    }]
    with pytest.raises(ValidationError):
        ConnectCompatibleFieldsRequest(source_node_id="a", target_node_id="b", expected_revision=-1)
