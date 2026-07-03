from __future__ import annotations

from typing import Any

from pydantic import BaseModel, ConfigDict, Field


class StatusPayload(BaseModel):
    code: str = ""
    message: str = ""
    field_path: str = ""
    suggestion: str = ""


class ErrorResponse(BaseModel):
    ok: bool = False
    status: StatusPayload


class HealthResponse(BaseModel):
    ok: bool
    service: str
    app_host_path: str
    workspace_root: str
    plugin_store_root: str


class RawJsonModel(BaseModel):
    model_config = ConfigDict(extra="allow")


JsonObject = dict[str, Any]


class CommandResult(BaseModel):
    ok: bool
    output_path: str | None = None
    status: StatusPayload | None = None
    raw: JsonObject = Field(default_factory=dict)
