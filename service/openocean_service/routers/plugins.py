from __future__ import annotations

from openocean_service.services.request_boundary import StructuredJsonRoute

from pathlib import Path
import shutil

from fastapi import APIRouter, Depends, File, UploadFile

from openocean_service.models.plugins import (
    InstallPluginRequest,
    BuildPluginRequest,
    BuildPluginResponse,
    PluginInspectResponse,
    CompositeDependencyGraphResponse,
    CompositeInspectionResponse,
    CompositeValidationResponse,
    ValidateCompositeRequest,
    PluginInstallResponse,
    PluginRemovalResponse,
    PluginListResponse,
)
from openocean_service.services.dependencies import engine_service
from openocean_service.services.engine_service import EngineService
from openocean_service.services.path_guard import PathGuardError

router = APIRouter(route_class=StructuredJsonRoute, prefix="/plugins", tags=["plugins"])


def _safe_upload_relative_path(filename: str) -> Path:
    normalized = filename.replace("\\", "/").lstrip("/")
    if not normalized:
        raise PathGuardError("uploaded package file has an empty name")
    path = Path(normalized)
    if path.is_absolute() or any(part in ("", ".", "..") for part in path.parts):
        raise PathGuardError(f"uploaded package file has an unsafe path: {filename}")
    return path


def _find_uploaded_apkg_root(upload_root: Path) -> Path:
    archives = [path for path in upload_root.iterdir() if path.is_file() and path.suffix == ".apkg"]
    if archives:
        if len(archives) != 1 or len(list(upload_root.iterdir())) != 1:
            raise PathGuardError("upload must contain exactly one compressed .apkg archive")
        return archives[0]
    if (upload_root / "package.json").is_file():
        return upload_root
    candidates = [path.parent for path in upload_root.rglob("package.json")]
    if len(candidates) != 1:
        raise PathGuardError("uploaded .apkg must contain exactly one package.json")
    candidate = candidates[0]
    if candidate.suffix != ".apkg":
        normalized = upload_root / f"{candidate.name}.apkg"
        if normalized.exists():
            raise PathGuardError("uploaded package root cannot be normalized safely")
        shutil.move(str(candidate), str(normalized))
        candidate = normalized
    return candidate


@router.get("", response_model=PluginListResponse, summary="List installed plugins")
def list_plugins(service: EngineService = Depends(engine_service)) -> dict:
    return service.list_plugins()


@router.post("/install", response_model=PluginInstallResponse, summary="Install local .apkg package")
def install_plugin(
    request: InstallPluginRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.install_plugin(request.apkg_path, request.mode)


@router.delete(
    "/{plugin_id}/{plugin_version}",
    response_model=PluginRemovalResponse,
    summary="Atomically uninstall an installed plugin package",
)
def uninstall_plugin(
    plugin_id: str,
    plugin_version: str,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.uninstall_plugin(plugin_id, plugin_version)


@router.post("/build", response_model=BuildPluginResponse, summary="Build an .apkg through the official canonical builder")
def build_plugin(
    request: BuildPluginRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.build_plugin_package(request.package_name, request.package_spec)


@router.post(
    "/install-upload",
    response_model=PluginInstallResponse,
    summary="Upload and install a compressed .apkg package",
)
async def install_uploaded_plugin(
    files: list[UploadFile] = File(..., description="One compressed .apkg file or a legacy directory package."),
    service: EngineService = Depends(engine_service),
) -> dict:
    if not files:
        raise PathGuardError("uploaded .apkg contains no files")
    upload_root = service.prepare_upload_root()
    try:
        for item in files:
            relative = _safe_upload_relative_path(item.filename or "")
            target = (upload_root / relative).resolve()
            try:
                target.relative_to(upload_root.resolve())
            except ValueError as exc:
                raise PathGuardError(f"uploaded file escapes package root: {item.filename}") from exc
            target.parent.mkdir(parents=True, exist_ok=True)
            content = await item.read()
            if len(content) > 128 * 1024 * 1024:
                raise PathGuardError(f"uploaded file is too large: {item.filename}")
            target.write_bytes(content)
        apkg_root = _find_uploaded_apkg_root(upload_root)
        result = service.install_uploaded_apkg(apkg_root)
    finally:
        service.cleanup_upload_root(upload_root)
    return result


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


@router.get(
    "/{plugin_id}/{plugin_version}/composite",
    response_model=CompositeInspectionResponse,
    summary="Inspect an installed immutable composite Blueprint package",
)
def inspect_composite_package(
    plugin_id: str,
    plugin_version: str,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.project_command({"command": "inspect_composite_package",
                                    "plugin_id": plugin_id,
                                    "plugin_version": plugin_version})


@router.get(
    "/{plugin_id}/{plugin_version}/composite/dependencies",
    response_model=CompositeDependencyGraphResponse,
    summary="Resolve an installed composite package dependency lock",
)
def composite_dependency_graph(
    plugin_id: str,
    plugin_version: str,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.project_command({"command": "resolve_package_dependency_graph",
                                    "plugin_id": plugin_id,
                                    "plugin_version": plugin_version})


@router.post(
    "/composites/validate",
    response_model=CompositeValidationResponse,
    summary="Validate a composite package through the C++ APKG validator",
)
def validate_composite_package(
    request: ValidateCompositeRequest,
    service: EngineService = Depends(engine_service),
) -> dict:
    return service.project_command({"command": "validate_composite_package",
                                    **request.model_dump()})
