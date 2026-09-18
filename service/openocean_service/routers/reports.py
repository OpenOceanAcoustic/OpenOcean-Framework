from __future__ import annotations

from openocean_service.services.request_boundary import StructuredJsonRoute

from fastapi import APIRouter, Depends

from openocean_service.models.reports import FileContentResponse, StructuredContentResponse
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService

router = APIRouter(route_class=StructuredJsonRoute, tags=["reports"])


@router.get("/runs/{run_id}/snapshot", response_model=StructuredContentResponse, summary="Read RunSnapshot content")
def get_snapshot(run_id: str, service: EngineService = Depends(engine_service)) -> dict:
    path, data = service.read_snapshot(run_id)
    return {"ok": True, "path": str(path), "data": data}


@router.get("/runs/{run_id}/report", response_model=FileContentResponse, summary="Read HTML report content")
def get_report(run_id: str, service: EngineService = Depends(engine_service)) -> dict:
    path, content = service.read_report(run_id)
    return {"ok": True, "path": str(path), "content": content}


@router.get("/runs/{run_id}/preview", response_model=StructuredContentResponse,
            summary="Read an explicit bounded scalar-grid preview from the run snapshot")
def get_preview(run_id: str, output_id: str, service: EngineService = Depends(engine_service)) -> dict:
    path, data = service.read_preview(run_id, output_id)
    return {"ok": True, "path": str(path), "data": data}
