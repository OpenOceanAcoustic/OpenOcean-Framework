from __future__ import annotations

from openocean_service.services.request_boundary import StructuredJsonRoute

from typing import Any

from fastapi import APIRouter, Body, Depends, Query

from openocean_service.models.projects import (
    AssetBindingRequest,
    AssetDiffRequest,
    AssetDiffResponse,
    AssetListResponse,
    AssetResponse,
    AuthorRequest,
    BlueprintTransactionRequest,
    CreateProjectRequest,
    CreateBlueprintAssetRequest,
    OpenProjectRequest,
    ProjectAssetViewStateModel,
    ProjectAssetViewStateResponse,
    ProjectResponse,
    RecoveryListResponse,
    TransactionHistoryResponse,
    TransactionResponse,
    UpdateBlueprintAssetRequest,
    UpdateBlueprintLanguageRequest,
    BuildCompositeRequest,
    CompositeBuildResponse,
    CompositeDerivationResponse,
    DeriveCompositeRequest,
)
from openocean_service.models.graphs import NodeTemplatesResponse
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService

router = APIRouter(route_class=StructuredJsonRoute, tags=["projects"])


@router.post("/projects", response_model=ProjectResponse, summary="Create a durable Blueprint project")
def create_project(request: CreateProjectRequest, service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "create_project", **request.model_dump()})


@router.post("/projects/open", response_model=ProjectResponse, summary="Open a Blueprint project")
def open_project(request: OpenProjectRequest, service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "open_project", **request.model_dump()})


@router.get("/projects/{project_id}", response_model=ProjectResponse)
def project_status(project_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "project_status", "project_id": project_id})


@router.post(
    "/projects/{project_id}/composites/derive",
    response_model=CompositeDerivationResponse,
    summary="Derive an immutable composite package into a project working copy",
)
def derive_composite(
    project_id: str,
    request: DeriveCompositeRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.project_command({"command": "derive_composite_to_project",
                                    "project_id": project_id,
                                    **request.model_dump()})


@router.post(
    "/projects/{project_id}/composites/build",
    response_model=CompositeBuildResponse,
    summary="Build a derived composite or publish a project Blueprint through the Official Builder",
)
def build_composite(
    project_id: str,
    request: BuildCompositeRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.project_command({"command": "build_composite_package",
                                    "project_id": project_id,
                                    **request.model_dump()})


@router.delete("/projects/{project_id}")
def close_project(project_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "close_project", "project_id": project_id})


@router.get("/projects/{project_id}/assets", response_model=AssetListResponse)
def list_assets(project_id: str, include_deleted: bool = Query(False),
                service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "list_blueprint_assets", "project_id": project_id,
                                    "include_deleted": include_deleted})


@router.post("/projects/{project_id}/assets", response_model=TransactionResponse)
def create_asset(
    project_id: str,
    request: CreateBlueprintAssetRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    payload = {"command": "create_blueprint_asset", "project_id": project_id,
               **request.model_dump(exclude_none=True)}
    result = service.project_command(payload)
    return {"ok": True, "transaction": result["transaction"]}


@router.get("/projects/{project_id}/assets/{asset_id}", response_model=AssetResponse)
def get_asset(project_id: str, asset_id: str,
              service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "get_blueprint_asset",
                                    "project_id": project_id, "asset_id": asset_id})


@router.patch("/projects/{project_id}/assets/{asset_id}", response_model=TransactionResponse)
def rename_asset(
    project_id: str,
    asset_id: str,
    request: UpdateBlueprintAssetRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    result = service.project_command({"command": "rename_blueprint_asset",
                                      "project_id": project_id, "asset_id": asset_id,
                                      **request.model_dump(exclude_none=True)})
    return {"ok": True, "transaction": result["transaction"]}


@router.delete("/projects/{project_id}/assets/{asset_id}", response_model=TransactionResponse)
def delete_asset(project_id: str, asset_id: str, request: AuthorRequest,
                 expected_revision: int | None = Query(default=None, ge=0),
                 service: EngineService = Depends(engine_service)) -> dict:
    payload: dict[str, Any] = {"command": "delete_blueprint_asset",
                              "project_id": project_id, "asset_id": asset_id,
                              "author": request.author}
    if expected_revision is not None:
        payload["expected_revision"] = expected_revision
    result = service.project_command(payload)
    return {"ok": True, "transaction": result["transaction"]}


@router.post("/projects/{project_id}/assets/{asset_id}/restore", response_model=TransactionResponse)
def restore_asset(project_id: str, asset_id: str, request: AuthorRequest,
                  service: EngineService = Depends(engine_service)) -> dict:
    result = service.project_command({"command": "restore_blueprint_asset",
                                      "project_id": project_id, "asset_id": asset_id,
                                      "author": request.author})
    return {"ok": True, "transaction": result["transaction"]}


@router.put("/projects/{project_id}/assets/{asset_id}/language", response_model=TransactionResponse)
def update_language(
    project_id: str,
    asset_id: str,
    request: UpdateBlueprintLanguageRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    result = service.project_command({"command": "update_blueprint_language_contract",
                                      "project_id": project_id, "asset_id": asset_id,
                                      **request.model_dump(exclude_none=True)})
    return {"ok": True, "transaction": result["transaction"]}


@router.get("/projects/{project_id}/assets/{asset_id}/view-state",
            response_model=ProjectAssetViewStateResponse)
def get_view_state(project_id: str, asset_id: str,
                   service: EngineService = Depends(engine_service)) -> dict:
    return service.get_project_asset_view_state(project_id, asset_id)


@router.put("/projects/{project_id}/assets/{asset_id}/view-state",
            response_model=ProjectAssetViewStateResponse)
def put_view_state(project_id: str, asset_id: str, state: ProjectAssetViewStateModel,
                   service: EngineService = Depends(engine_service)) -> dict:
    return service.put_project_asset_view_state(project_id, asset_id, state.model_dump())


@router.get("/projects/{project_id}/node-templates", response_model=NodeTemplatesResponse)
def project_node_templates(project_id: str,
                           service: EngineService = Depends(engine_service)) -> dict:
    return service.list_blueprint_node_templates(project_id)


@router.post("/projects/{project_id}/transactions", response_model=TransactionResponse)
def apply_transaction(project_id: str, request: BlueprintTransactionRequest,
                      service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "apply_blueprint_transaction",
                                    "project_id": project_id, "transaction": request.transaction})


@router.get("/projects/{project_id}/transactions", response_model=TransactionHistoryResponse)
def history(project_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "project_history", "project_id": project_id})


@router.post("/projects/{project_id}/transactions/undo", response_model=TransactionResponse)
def undo(project_id: str, request: AuthorRequest,
         service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "undo_project_transaction",
                                    "project_id": project_id, "author": request.author})


@router.post("/projects/{project_id}/transactions/redo", response_model=TransactionResponse)
def redo(project_id: str, request: AuthorRequest,
         service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "redo_project_transaction",
                                    "project_id": project_id, "author": request.author})


@router.post("/projects/{project_id}/checkpoint")
def checkpoint(project_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "save_project_checkpoint", "project_id": project_id})


@router.put("/sessions/{session_id}/asset-binding")
def bind_session(session_id: str, request: AssetBindingRequest,
                 service: EngineService = Depends(engine_service)) -> dict:
    return service.bind_session_to_asset(session_id, request.project_id, request.asset_id)


@router.post("/projects/{project_id}/assets/{asset_id}/autosave")
def autosave(project_id: str, asset_id: str,
             service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "autosave_blueprint_asset",
                                    "project_id": project_id, "asset_id": asset_id})


@router.get("/projects/{project_id}/recovery", response_model=RecoveryListResponse)
def recovery_candidates(project_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "project_recovery_candidates", "project_id": project_id})


@router.post("/projects/{project_id}/recovery/{candidate_id}", response_model=TransactionResponse)
def recover(project_id: str, candidate_id: str, request: AuthorRequest,
            service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "recover_blueprint_asset", "project_id": project_id,
                                    "candidate_id": candidate_id, "author": request.author})


@router.delete("/projects/{project_id}/recovery/{candidate_id}")
def discard_recovery(project_id: str, candidate_id: str,
                     service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "discard_project_recovery_candidate",
                                    "project_id": project_id, "candidate_id": candidate_id})


@router.delete("/projects/{project_id}/trash")
def empty_trash(project_id: str, service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "empty_project_trash", "project_id": project_id})


@router.post("/projects/{project_id}/diff", response_model=AssetDiffResponse)
def diff_assets(project_id: str, request: AssetDiffRequest,
                service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "diff_blueprint_assets", "project_id": project_id,
                                    **request.model_dump()})


@router.get("/projects/{project_id}/assets/{asset_id}/function-signature")
def function_signature(project_id: str, asset_id: str,
                       service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "inspect_function_signature",
                                    "project_id": project_id, "asset_id": asset_id})


@router.get("/projects/{project_id}/assets/{asset_id}/interface-bindings")
def interface_bindings(project_id: str, asset_id: str,
                       service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "list_interface_bindings",
                                    "project_id": project_id, "asset_id": asset_id})


@router.post("/projects/{project_id}/assets/{asset_id}/validate")
def validate_asset(project_id: str, asset_id: str,
                   service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "validate_blueprint_asset",
                                    "project_id": project_id, "asset_id": asset_id})


@router.post("/projects/{project_id}/assets/{asset_id}/run")
def run_asset(project_id: str, asset_id: str,
              options: dict = Body(default_factory=dict),
              service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "run_blueprint_asset",
                                    "project_id": project_id, "asset_id": asset_id,
                                    **options})


@router.get("/runs/{run_id}/language")
def language_status(run_id: str,
                    service: EngineService = Depends(engine_service)) -> dict:
    return service.project_command({"command": "language_program_status",
                                    "run_id": run_id})
