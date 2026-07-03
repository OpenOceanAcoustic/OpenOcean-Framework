from __future__ import annotations

from typing import Any

from pydantic import BaseModel, ConfigDict, Field


class SetGraphRequest(BaseModel):
    model_config = ConfigDict(
        json_schema_extra={
            "example": {
                "graph_json": {
                    "id": "ui.graph",
                    "metadata": {"name": "UI Graph", "version": 1, "description": "", "ui": {}},
                    "nodes": [],
                    "edges": [],
                    "subgraphs": [],
                }
            }
        }
    )

    graph_json: dict[str, Any] | str = Field(description="Blueprint Graph JSON object or serialized JSON string.")


class GraphResponse(BaseModel):
    ok: bool = Field(default=True, description="True when graph export succeeded.")
    session_id: str = Field(description="Session owning the graph.")
    graph_revision: int = Field(description="Current graph revision.")
    graph_json: dict[str, Any] | str = Field(description="Blueprint Graph JSON.")


class GraphPatchRequest(BaseModel):
    model_config = ConfigDict(
        json_schema_extra={
            "example": {
                "operations": [
                    {
                        "kind": "set_graph_metadata",
                        "metadata": {
                            "name": "Patched graph",
                            "version": 2,
                            "description": "Updated by UI.",
                            "ui": {},
                        },
                    }
                ]
            }
        }
    )

    operations: list[dict[str, Any]] = Field(default_factory=list, description="Typed graph patch operations.")


class LoadInstalledSampleRequest(BaseModel):
    plugin_id: str = Field(description="Installed plugin id.")
    plugin_version: str = Field(default="", description="Plugin version, or latest/default if omitted.")
    node_id: str = Field(default="sample_node", description="Node id to receive the sample payload.")


class ValidateGraphResponse(BaseModel):
    ok: bool = Field(description="True when compiler validation succeeded.")
    result: dict = Field(description="Runner compile diagnostics and plan summary.")
