from __future__ import annotations

from typing import Any

from pydantic import BaseModel, Field


class SetGraphRequest(BaseModel):
    graph_json: dict[str, Any] | str


class GraphResponse(BaseModel):
    ok: bool = True
    session_id: str
    graph_revision: int
    graph_json: dict[str, Any] | str


class GraphPatchRequest(BaseModel):
    operations: list[dict[str, Any]] = Field(default_factory=list)


class LoadInstalledSampleRequest(BaseModel):
    plugin_id: str
    plugin_version: str = ""
    node_id: str = "sample_node"


class ValidateGraphResponse(BaseModel):
    ok: bool
    result: dict
