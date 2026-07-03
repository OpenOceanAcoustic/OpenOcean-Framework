from __future__ import annotations

from pydantic import BaseModel, ConfigDict, Field

from openocean_service.models.common import ErrorResponse


CONTRACT_VERSION = "post-m20-ui-control-plane-v1"


class ContractEndpoint(BaseModel):
    method: str = Field(description="HTTP method.")
    path: str = Field(description="Stable REST path.")
    purpose: str = Field(description="UI-facing purpose of this endpoint.")


class ContractResponse(BaseModel):
    model_config = ConfigDict(
        json_schema_extra={
            "example": {
                "ok": True,
                "contract_version": CONTRACT_VERSION,
                "lifecycle_states": [
                    "idle",
                    "running",
                    "pausing",
                    "paused",
                    "completed",
                    "failed",
                    "cancelled",
                ],
                "event_polling": "GET /runs/{run_id}/events?sequence=N",
            }
        }
    )

    ok: bool = Field(default=True, description="True when the contract was returned.")
    contract_version: str = Field(description="Stable UI control plane contract version.")
    service_name: str = Field(description="Human-readable service name.")
    endpoints: list[ContractEndpoint] = Field(description="Stable REST endpoints.")
    lifecycle_states: list[str] = Field(description="Run/session lifecycle states exposed to UI.")
    run_controls: list[str] = Field(description="Supported run control commands.")
    event_polling: str = Field(description="HTTP polling policy for live events.")
    error_envelope: ErrorResponse = Field(description="Canonical error response shape.")
    graph_editing: dict = Field(description="Graph editing rules and active-run restrictions.")
    fact_sources: list[str] = Field(description="Audited fact sources for run results.")
