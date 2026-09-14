from __future__ import annotations

from openocean_service.services.request_boundary import StructuredJsonRoute

from fastapi import APIRouter, Depends

from openocean_service.models.graphs import (
    BlueprintDocumentResponse,
    GraphMutationResponse,
    ConnectCompatibleFieldsRequest,
    ConnectExecSocketsRequest,
    CreateFlowNodeRequest,
    CreateNodeFromTemplateRequest,
    UpdatePluginReferenceRequest,
    ConnectSocketsRequest,
    UpdateNodeFieldRequest,
    GraphPatchRequest,
    GraphResponse,
    LoadInstalledSampleRequest,
    SetGraphRequest,
    SetExecutionModelRequest,
    SetBlueprintDocumentRequest,
    SocketControlRequest,
    SocketSinkRequest,
    ValidateGraphResponse,
)
from openocean_service.models.sessions import SessionResponse
from openocean_service.routers.sessions import _session_response
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService

router = APIRouter(route_class=StructuredJsonRoute, prefix="/sessions/{session_id}/graph", tags=["graphs"])
document_router = APIRouter(route_class=StructuredJsonRoute, prefix="/sessions/{session_id}/blueprint", tags=["blueprints"])


@document_router.put("", response_model=BlueprintDocumentResponse, summary="Replace canonical Blueprint document")
def set_blueprint_document(
    session_id: str,
    request: SetBlueprintDocumentRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.set_blueprint_document(session_id, request.blueprint_document)


@document_router.get("", response_model=BlueprintDocumentResponse, summary="Export canonical Blueprint document")
def get_blueprint_document(
    session_id: str,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.get_blueprint_document(session_id)


@router.put("", response_model=SessionResponse, summary="Replace session graph JSON")
def set_graph(
    session_id: str,
    request: SetGraphRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return _session_response(service.set_graph(session_id, request.graph))


@router.get("", response_model=GraphResponse, summary="Export session graph JSON")
def get_graph(session_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return service.get_graph(session_id)


@router.patch("", response_model=SessionResponse, summary="Apply graph patch operations")
def apply_graph_patch(
    session_id: str,
    request: GraphPatchRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return _session_response(
        service.apply_graph_patch(session_id, request.operations, request.expected_revision)
    )


@router.post("/socket-control", response_model=GraphMutationResponse, summary="Create a value control for a field socket")
def create_socket_control(
    session_id: str,
    request: SocketControlRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.create_socket_control(
        session_id,
        request.target_node_id,
        request.target_pin_id,
        request.target_path,
        request.control_kind,
        request.value,
    )


@router.post("/socket-sink", response_model=GraphMutationResponse, summary="Create a sink for an output field socket")
def create_socket_sink(
    session_id: str,
    request: SocketSinkRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.create_socket_sink(
        session_id,
        request.source_node_id,
        request.source_pin_id,
        request.source_path,
        request.sink_kind,
        request.path,
    )


@router.put("/execution-model", response_model=BlueprintDocumentResponse, summary="Select graph execution semantics")
def set_execution_model(
    session_id: str,
    request: SetExecutionModelRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.set_graph_execution_model(
        session_id, request.execution_model, request.expected_revision
    )


@router.post("/flow-nodes", response_model=GraphMutationResponse, summary="Create a Framework flow node")
def create_flow_node(
    session_id: str,
    request: CreateFlowNodeRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.create_flow_node(
        session_id, request.kind, request.position_x, request.position_y
    )


@router.post("/exec-connections", response_model=GraphMutationResponse, summary="Connect execution-token sockets")
def connect_exec_sockets(
    session_id: str,
    request: ConnectExecSocketsRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.connect_exec_sockets(session_id, request.model_dump())


@router.post("/nodes", response_model=GraphMutationResponse, summary="Create a plugin node from a backend template")
def create_node_from_template(
    session_id: str,
    request: CreateNodeFromTemplateRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.create_node_from_template(
        session_id, request.template_id or "", request.position_x, request.position_y,
        request.template.model_dump() if request.template is not None else None
    )


@router.post("/connections", response_model=GraphMutationResponse, summary="Connect two declared field sockets")
def connect_sockets(
    session_id: str,
    request: ConnectSocketsRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.connect_blueprint_sockets(session_id, request.model_dump())


@router.post("/connections/compatible", response_model=GraphMutationResponse, summary="Connect unique contract ports and return ambiguous candidates")
def connect_compatible_fields(
    session_id: str,
    request: ConnectCompatibleFieldsRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.connect_compatible_fields(
        session_id, request.source_node_id, request.target_node_id, request.expected_revision,
        [choice.model_dump() for choice in request.selected_connections]
    )


@router.put("/nodes/{node_id}/fields", response_model=GraphMutationResponse, summary="Set an unconnected plugin input field")
def update_node_field(
    session_id: str,
    node_id: str,
    request: UpdateNodeFieldRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.update_node_field_value(
        session_id, node_id, request.pin_id, request.path, request.value
    )


@router.delete("/connections/{edge_id}", response_model=GraphMutationResponse, summary="Remove a Blueprint connection")
def remove_connection(
    session_id: str,
    edge_id: str,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.remove_blueprint_connection(session_id, edge_id)


@router.post("/load-installed-sample", response_model=SessionResponse, summary="Load installed plugin sample")
def load_installed_sample(
    session_id: str,
    request: LoadInstalledSampleRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return _session_response(
        service.load_installed_sample(
            session_id,
            request.plugin_id,
            request.plugin_version,
            request.node_id,
        )
    )


@router.post("/validate", response_model=ValidateGraphResponse, summary="Validate graph through Runner compile path")
def validate_graph(session_id: str, service: EngineService = Depends(engine_service)) -> dict:
    result = service.validate_graph(session_id)
    return {
        "ok": bool(result.get("validation_ok", result.get("ok", False))),
        "result": result.get("result", result),
    }


@router.put("/nodes/{node_id}/plugin-reference", response_model=GraphMutationResponse,
            summary="Explicitly update one parent call site to an installed plugin template")
def update_plugin_reference(session_id: str, node_id: str, request: UpdatePluginReferenceRequest,
                            service: EngineService = Depends(engine_service)) -> dict:
    return service.update_plugin_reference(session_id, node_id, request.template_id or "", request.expected_revision,
        request.template.model_dump() if request.template is not None else None)
