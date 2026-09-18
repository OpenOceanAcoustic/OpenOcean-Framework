from __future__ import annotations

from pydantic import BaseModel, ConfigDict, Field

from openocean_service.models.common import ErrorResponse


CONTRACT_VERSION = "openocean.service.rest.v1"
APP_CONTROL_CONTRACT_VERSION = "openocean.app_host.control.v1"


class ContractEndpoint(BaseModel):
    method: str = Field(description="HTTP method.")
    path: str = Field(description="Stable REST path.")
    purpose: str = Field(description="UI-facing purpose of this endpoint.")


class AppHostCommandDescriptor(BaseModel):
    name: str = Field(description="Stable app_host command name.")
    category: str = Field(description="Command category: host, session, plugin, graph, or run.")
    required_fields: list[str] = Field(default_factory=list, description="Required request fields.")
    purpose: str = Field(description="Human-readable command purpose.")
    scenario_safe: bool = Field(default=True, description="True when allowed in scenario mode.")
    interactive_safe: bool = Field(default=True, description="True when allowed in interactive mode.")
    mutates_graph: bool = Field(default=False, description="True when command edits session graph state.")
    controls_run: bool = Field(default=False, description="True when command starts or controls a run.")


class ContractResponse(BaseModel):
    model_config = ConfigDict(
        json_schema_extra={
            "example": {
                "ok": True,
                "contract_version": CONTRACT_VERSION,
                "app_control_contract_version": APP_CONTROL_CONTRACT_VERSION,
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
    product_version: str = Field(description="OpenOcean product release version.")
    framework_version: str = Field(description="OpenOcean Framework component version.")
    service_version: str = Field(description="OpenOcean Service component version.")
    studio_version: str = Field(description="OpenOcean Studio component version.")
    contract_versions: dict[str, str] = Field(description="Independent protocol contract versions.")
    source_commit: str = Field(description="Framework source commit used for this build.")
    build_type: str = Field(description="C++ product build type.")
    target_arch: str = Field(description="Target processor architecture.")
    service_name: str = Field(description="Human-readable service name.")
    endpoints: list[ContractEndpoint] = Field(description="Stable REST endpoints.")
    lifecycle_states: list[str] = Field(description="Run/session lifecycle states exposed to UI.")
    run_outcomes: list[str] = Field(description="Audited Runner/RunSnapshot outcomes.")
    run_controls: list[str] = Field(description="Supported run control commands.")
    event_polling: str = Field(description="HTTP polling policy for live events.")
    error_envelope: ErrorResponse = Field(description="Canonical error response shape.")
    graph_editing: dict = Field(description="Graph editing rules and active-run restrictions.")
    control_policy: dict = Field(description="Framework-owned default control outcome routing.")
    fact_sources: list[str] = Field(description="Audited fact sources for run results.")
    capabilities: list[str] = Field(default_factory=lambda: ["structured_documents.v1", "field_path_segments.v1"])
    app_control_contract_version: str = Field(description="C++ Application Control command contract version.")
    app_host_commands: list[AppHostCommandDescriptor] = Field(description="Authoritative app_host command catalog.")
