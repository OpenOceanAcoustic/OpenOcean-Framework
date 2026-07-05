from __future__ import annotations

from fastapi import APIRouter, Depends

from openocean_service.models.plugins import (
    InstallPluginRequest,
    PluginInspectResponse,
    PluginInstallResponse,
    PluginListResponse,
)
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService

router = APIRouter(prefix="/plugins", tags=["plugins"])


@router.get("", response_model=PluginListResponse, summary="List installed plugins")
def list_plugins(service: EngineService = Depends(engine_service)) -> dict:
    return service.list_plugins()


@router.post("/install", response_model=PluginInstallResponse, summary="Install local .apkg package")
def install_plugin(
    request: InstallPluginRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.install_plugin(request.apkg_path)


@router.get(
    "/{plugin_id}/{plugin_version}/inspect",
    response_model=PluginInspectResponse,
    summary="Inspect installed plugin manifest and payload interface metadata",
)
def inspect_plugin(
    plugin_id: str,
    plugin_version: str,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.inspect_plugin(plugin_id, plugin_version)
