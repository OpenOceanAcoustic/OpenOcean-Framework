from __future__ import annotations

from contextlib import asynccontextmanager

from fastapi import FastAPI, Request
from fastapi.exceptions import RequestValidationError
from fastapi.responses import JSONResponse
from fastapi.staticfiles import StaticFiles

from openocean_service.adapters.app_host import AppHostError
from openocean_service.config import ServiceConfig, load_config
from openocean_service.models.contract import CONTRACT_VERSION
from openocean_service.routers import blueprint, contract, graphs, health, ops, plugins, projects, reports, runs, sessions
from openocean_service.services.engine_service import EngineService
from openocean_service.services.logging_config import configure_service_logging
from openocean_service.services.path_guard import PathGuardError


def status_payload(code: str, message: str, field_path: str, suggestion: str) -> dict:
    return {
        "code": code,
        "message": message,
        "field_path": field_path,
        "suggestion": suggestion,
    }


def create_app(config: ServiceConfig | None = None) -> FastAPI:
    config = config or load_config()
    logger = configure_service_logging(config)
    service = EngineService(config, logger=logger)

    @asynccontextmanager
    async def lifespan(_: FastAPI):
        yield
        close = getattr(service.adapter, "close", None)
        if close is not None:
            close()

    app = FastAPI(title="OpenOcean FastAPI UI Control Plane", version=CONTRACT_VERSION,
                  lifespan=lifespan)
    app.state.engine_service = service
    app.state.service_logger = logger

    api_routers = (
        contract.router,
        blueprint.router,
        health.router,
        ops.router,
        plugins.router,
        projects.router,
        sessions.router,
        graphs.router,
        graphs.document_router,
        runs.router,
        reports.router,
    )
    for router in api_routers:
        app.include_router(router)
    if config.ui_dist_root is not None:
        if not config.ui_dist_root.is_dir() or not (config.ui_dist_root / "index.html").is_file():
            raise ValueError("configured Studio distribution is missing index.html")
        for router in api_routers:
            app.include_router(router, prefix="/api", include_in_schema=False)

    @app.exception_handler(AppHostError)
    async def app_host_error_handler(_: Request, exc: AppHostError) -> JSONResponse:
        code = str(exc.status.get("code", ""))
        field_path = str(exc.status.get("field_path", ""))
        message = str(exc.status.get("message", "")).lower()
        if code == "FileNotFound" and field_path == "OPENOCEAN_APP_HOST":
            http_status = 502
        elif code == "ResourceExhausted":
            http_status = 429
        elif code == "PluginVersionMismatch":
            http_status = 409
        elif code in {"PluginNotFound", "FileNotFound", "MissingDependency"}:
            http_status = 404
        elif code == "InvalidArgument" and (
            "revision" in field_path or "sequence" in field_path or "conflict" in message
        ):
            http_status = 409
        else:
            http_status = 502
        return JSONResponse(status_code=http_status, content={"ok": False, "status": exc.status})

    @app.exception_handler(PathGuardError)
    async def path_guard_error_handler(_: Request, exc: PathGuardError) -> JSONResponse:
        return JSONResponse(
            status_code=400,
            content={
                "ok": False,
                "status": status_payload(
                    "InvalidArgument",
                    str(exc),
                    "path",
                    "Use a valid path inside the configured service boundary.",
                ),
            },
        )

    @app.exception_handler(ValueError)
    async def value_error_handler(_: Request, exc: ValueError) -> JSONResponse:
        return JSONResponse(
            status_code=400,
            content={
                "ok": False,
                "status": status_payload(
                    "InvalidArgument",
                    str(exc),
                    "request",
                    "Fix the request payload.",
                ),
            },
        )

    @app.exception_handler(RequestValidationError)
    async def request_validation_error_handler(_: Request, exc: RequestValidationError) -> JSONResponse:
        return JSONResponse(
            status_code=422,
            content={
                "ok": False,
                "status": status_payload(
                    "InvalidArgument",
                    str(exc.errors()[0].get("msg", "request validation failed"))
                    if exc.errors()
                    else "request validation failed",
                    ".".join(str(part) for part in exc.errors()[0].get("loc", ["request"]))
                    if exc.errors()
                    else "request",
                    "Fix the request payload to match the UI control plane contract.",
                ),
            },
        )

    @app.exception_handler(KeyError)
    async def key_error_handler(_: Request, exc: KeyError) -> JSONResponse:
        return JSONResponse(
            status_code=404,
            content={
                "ok": False,
                "status": status_payload(
                    "FileNotFound",
                    str(exc).strip("'"),
                    "id",
                    "Create the session or run before reading it.",
                ),
            },
        )

    @app.exception_handler(FileNotFoundError)
    async def file_not_found_handler(_: Request, exc: FileNotFoundError) -> JSONResponse:
        return JSONResponse(
            status_code=404,
            content={
                "ok": False,
                "status": status_payload(
                    "FileNotFound",
                    str(exc),
                    "file",
                    "Run the workflow before requesting this artifact.",
                ),
            },
        )

    if config.ui_dist_root is not None:
        app.mount("/", StaticFiles(directory=config.ui_dist_root, html=True), name="studio")

    return app


app = create_app()
