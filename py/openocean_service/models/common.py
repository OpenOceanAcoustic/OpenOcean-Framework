from __future__ import annotations

from typing import Any

from pydantic import BaseModel, ConfigDict, Field


class StatusPayload(BaseModel):
    model_config = ConfigDict(
        json_schema_extra={
            "example": {
                "code": "InvalidArgument",
                "message": "session graph cannot be modified while a run is active",
                "field_path": "session.lifecycle",
                "suggestion": "Pause, cancel, or wait for the active run before editing.",
            }
        }
    )

    code: str = Field(default="", description="Stable machine-readable status code.")
    message: str = Field(default="", description="Human-readable error message.")
    field_path: str = Field(default="", description="Request or state field that caused the error.")
    suggestion: str = Field(default="", description="Actionable recovery hint.")


class ErrorResponse(BaseModel):
    ok: bool = Field(default=False, description="Always false for error responses.")
    status: StatusPayload = Field(description="Structured error payload.")


class HealthResponse(BaseModel):
    ok: bool = Field(description="True when the service is available.")
    service: str = Field(description="Service identifier.")
    app_host_path: str = Field(description="Configured openocean_app_host executable path.")
    workspace_root: str = Field(description="Service workspace root.")
    plugin_store_root: str = Field(description="Configured plugin store root.")


class RawJsonModel(BaseModel):
    model_config = ConfigDict(extra="allow")


JsonObject = dict[str, Any]


class CommandResult(BaseModel):
    ok: bool
    output_path: str | None = None
    status: StatusPayload | None = None
    raw: JsonObject = Field(default_factory=dict)
