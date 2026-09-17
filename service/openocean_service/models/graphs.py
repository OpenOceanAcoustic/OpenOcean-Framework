from __future__ import annotations

from typing import Any, Literal

from pydantic import AliasChoices, BaseModel, ConfigDict, Field, computed_field, field_validator, model_validator
from .structured import StructuredRequest, validate_path


class SetGraphRequest(StructuredRequest):
    legacy_fields = {"graph_json": "graph"}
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

    graph: dict[str, Any] = Field(description="Structured Blueprint graph.")


class GraphResponse(BaseModel):
    ok: bool = Field(default=True, description="True when graph export succeeded.")
    session_id: str = Field(description="Session owning the graph.")
    graph_revision: int = Field(description="Current graph revision.")
    graph: dict[str, Any] = Field(description="Structured Blueprint graph.")

    @computed_field(deprecated=True)
    @property
    def graph_json(self) -> dict[str, Any]:
        return self.graph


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

    expected_revision: int | None = Field(
        default=None,
        ge=0,
        description="Optimistic-concurrency revision from the latest Blueprint document.",
    )
    operations: list[dict[str, Any]] = Field(default_factory=list, description="Typed graph patch operations.")


class SetBlueprintDocumentRequest(StructuredRequest):
    legacy_fields = {"blueprint_document_json": "blueprint_document"}
    blueprint_document: dict[str, Any] = Field(
        description="Versioned openocean.blueprint_document JSON."
    )


class BlueprintDocumentResponse(BaseModel):
    ok: bool = True
    session_id: str
    graph_revision: int
    blueprint_document: dict[str, Any]
    graph: dict[str, Any]

    @computed_field(deprecated=True)
    @property
    def blueprint_document_json(self) -> dict[str, Any]:
        return self.blueprint_document

    @computed_field(deprecated=True)
    @property
    def graph_json(self) -> dict[str, Any]:
        return self.graph


class BlueprintSocketDescriptor(BaseModel):
    socket_id: str = Field(description="Opaque descriptor identity; do not parse it.")
    path: list[str | int] = Field(default_factory=list)
    has_default: bool = False
    default_data: Any = None
    node_template_id: str = Field(description="Owning node template id.")
    pin_id: str = Field(description="Blueprint pin id that owns this field socket.")
    field_path: str = Field(description="Dot-path field inside the pin payload.")
    direction: str = Field(description="Socket direction: input or output.")
    socket_kind: str = Field(default="data", description="Socket kind: data, exec, or private parameter.")
    schema_version: str = ""
    min: float | None = None
    max: float | None = None
    role: str = ""
    schema_id: str = Field(description="Payload schema id.")
    type_id: str = Field(description="Pin or payload type id.")
    value_type: str = Field(description="Field value type from plugin schema.")
    unit: str = Field(default="", description="Declared physical or logical unit, when present.")
    shape: list[int] = Field(default_factory=list, description="Declared whole-field shape.")
    semantic_tags: list[str] = Field(
        default_factory=list,
        description="Semantic compatibility tags required for direct socket connections.",
    )
    required: bool = Field(default=False, description="True when the field must be provided.")
    widget: str = Field(default="", description="Recommended UI widget.")
    enum_values: list[str] = Field(default_factory=list, description="Allowed enum values.")
    default_value: str = Field(default="", description="Serialized default value, if any.")
    connectable: bool = Field(default=True, description="Whether UI may connect this field socket.")
    group: str = Field(default="", description="Editor grouping label.")
    importance: str = Field(default="normal", description="primary, normal, advanced, or hidden editor importance.")
    display_name: str = Field(default="", description="Human-readable field name.")
    description: str = Field(default="", description="Human-readable field help.")
    outcome_id: str = Field(default="", description="Stable semantic outcome id for exec outputs.")
    outcome_class: str = Field(
        default="", description="success, control, failure, or cancellation outcome class."
    )
    terminal_allowed: bool = Field(
        default=False, description="Whether an unconnected success outlet may complete activation."
    )
    default_route: str = Field(
        default="", description="Backend-derived route used while this outcome is unconnected."
    )


class BlueprintNodeTemplate(BaseModel):
    package_execution_kind: str = Field(default="unknown", description="Backend package execution kind: native_worker, python_worker, generic_cli, or blueprint_program.")
    node_template_id: str = Field(description="Stable backend template id.")
    manifest_node_id: str = Field(description="Manifest node kind.")
    display_name: str = Field(description="Human-readable node template name.")
    plugin_display_name: str = Field(default="", description="Package display name from the installed APKG manifest.")
    plugin_id: str = Field(description="Owning plugin id.")
    plugin_version: str = Field(description="Owning plugin version.")
    abi_version: str = Field(description="ABI version recorded by the package.")
    category: str = Field(default="algorithm", description="algorithm, adapter, output, flow, language, or compatibility.")
    node_role: str = Field(default="algorithm", description="Canonical package role: algorithm, adapter, source, sink, or visualization.")
    activation_mode: str = Field(
        default="exec_action",
        description="Runtime activation semantics: exec_action or pure_data.",
    )
    flow_node_kind: str = Field(default="", description="Framework flow-node kind, when category is flow.")
    adapter_source_schema_id: str = ""
    adapter_target_schema_id: str = ""
    adapter_lossless: bool = False
    adapter_deterministic: bool = True
    adapter_stateful: bool = False
    adapter_streaming: bool = False
    language_node_kind: str = Field(default="", description="Blueprint language node kind, when applicable.")
    target_asset_id: str = Field(default="", description="Target function or interface AssetId, when applicable.")
    interface_method_id: str = Field(default="", description="Target interface method, when applicable.")
    sockets: list[BlueprintSocketDescriptor] = Field(default_factory=list, description="Field-level sockets.")


class NodeTemplatesResponse(BaseModel):
    ok: bool = Field(default=True, description="True when templates were listed.")
    template_count: int = Field(description="Number of returned node templates.")
    templates: list[BlueprintNodeTemplate] = Field(description="Installed plugin and builtin node templates.")


class AdapterRecommendation(BaseModel):
    node_template_id: str
    plugin_id: str
    plugin_version: str
    manifest_node_id: str
    display_name: str
    source_schema_id: str
    target_schema_id: str
    lossless: bool = False
    deterministic: bool = True
    stateful: bool = False
    streaming: bool = False


class AdapterRecommendationsResponse(BaseModel):
    ok: bool = True
    recommendation_count: int
    recommendations: list[AdapterRecommendation]


class SocketControlRequest(StructuredRequest):
    legacy_paths = {'target_field': 'target_path'}
    model_config = ConfigDict(
        json_schema_extra={
            "example": {
                "target_node_id": "sample_node",
                "target_pin_id": "input",
                "target_field": "sample_count",
                "control_kind": "number",
                "value": 50.0,
            }
        }
    )

    target_node_id: str = Field(description="Target plugin node id.")
    target_pin_id: str = Field(description="Target input pin id.")
    target_path: list[str | int] = Field(description="Field path segments; empty means whole object.")
    control_kind: Literal["auto", "number", "string", "bool", "enum", "json", "array", "file_path", "filepath"] | None = Field(default=None, description="Optional control kind; backend infers when omitted.")
    value: Any | None = Field(default=None, description="Optional initial value for the created control node.")


    _paths = field_validator('target_path', mode="before")(validate_path)

class SocketSinkRequest(StructuredRequest):
    legacy_paths = {'source_field': 'source_path'}
    model_config = ConfigDict(
        json_schema_extra={
            "example": {
                "source_node_id": "sample_node",
                "source_pin_id": "output",
                "source_field": "artifacts",
                "sink_kind": "save_artifact",
                "path": "D:/OpenOcean/exports/oob-output.shd",
            }
        }
    )

    source_node_id: str = Field(description="Source plugin node id.")
    source_pin_id: str = Field(description="Source output pin id.")
    source_path: list[str | int] = Field(description="Field path segments; empty means whole object.")
    sink_kind: Literal["save_json", "save_artifact", "plot_preview"] = Field(description="Declared output sink kind.")
    path: str | None = Field(
        default=None,
        description="Optional output path. Domain output plugins define and validate their own path contract.",
    )


    _paths = field_validator('source_path', mode="before")(validate_path)

class ConnectionCandidate(StructuredRequest):
    legacy_paths = {"source_field": "source_path", "target_field": "target_path"}
    source_pin_id: str = ""
    source_path: list[str | int] = Field(default_factory=list)
    target_pin_id: str
    target_path: list[str | int] = Field(default_factory=list)
    status: str = ""
    _paths = field_validator('source_path', 'target_path', mode="before")(validate_path)


class GraphMutationResponse(BaseModel):
    ok: bool = Field(default=True, description="True when graph mutation succeeded.")
    session_id: str = Field(description="Mutated UI session id.")
    graph_revision: int = Field(description="New graph revision.")
    created_node_id: str = Field(description="Node id created by the backend.")
    created_edge_id: str = Field(description="Edge id created by the backend.")
    updated_node_id: str = Field(default="", description="Existing call site explicitly updated by the backend.")
    affected_binding_count: int = Field(default=0, description="Number of connections created atomically.")
    connection_candidates: list[ConnectionCandidate] = Field(default_factory=list)
    graph: dict[str, Any] = Field(
        validation_alias=AliasChoices("graph", "graph_json"),
        description="Updated structured Blueprint graph.",
    )

    @computed_field(deprecated=True)
    @property
    def graph_json(self) -> dict[str, Any]:
        return self.graph


class NodeTemplateReference(BaseModel):
    plugin_id: str = Field(min_length=1)
    plugin_version: str = Field(min_length=1)
    manifest_node_id: str = Field(min_length=1)
    target_asset_id: str = ""

class TemplateSelection(BaseModel):
    template: NodeTemplateReference | None = None
    template_id: str | None = None  # Compatibility DTO only; never split.
    @model_validator(mode="after")
    def single_representation(self):
        if (self.template is None) == (self.template_id is None):
            raise ValueError("provide exactly one template representation")
        return self

class CreateNodeFromTemplateRequest(TemplateSelection):
    position_x: float = 0.0
    position_y: float = 0.0


class UpdatePluginReferenceRequest(TemplateSelection):
    expected_revision: int = Field(ge=0)


class SetExecutionModelRequest(BaseModel):
    execution_model: str = Field(description="Explicit graph execution model: dataflow or hybrid_token.")
    expected_revision: int | None = Field(default=None, ge=0)


class CreateFlowNodeRequest(BaseModel):
    kind: str = Field(description="Framework-owned flow node kind, such as entry or branch.")
    position_x: float = 0.0
    position_y: float = 0.0


class ConnectExecSocketsRequest(BaseModel):
    source_node_id: str
    source_pin_id: str
    target_node_id: str
    target_pin_id: str


class ConnectSocketsRequest(StructuredRequest):
    legacy_paths = {'source_field': 'source_path', 'target_field': 'target_path'}
    source_node_id: str
    source_pin_id: str
    source_path: list[str | int] = Field(description="Field path segments; empty means whole object.")
    target_node_id: str
    target_pin_id: str
    target_path: list[str | int] = Field(description="Field path segments; empty means whole object.")


    _paths = field_validator('source_path', 'target_path', mode="before")(validate_path)

class ConnectCompatibleFieldsRequest(BaseModel):
    source_node_id: str
    target_node_id: str
    expected_revision: int | None = Field(default=None, ge=0)
    selected_connections: list[ConnectionCandidate] = Field(default_factory=list)


class UpdateNodeFieldRequest(StructuredRequest):
    legacy_paths = {'field_path': 'path'}
    pin_id: str
    path: list[str | int] = Field(description="Field path segments; empty means whole object.")
    value: Any


    _paths = field_validator('path', mode="before")(validate_path)

class LoadInstalledSampleRequest(BaseModel):
    plugin_id: str = Field(description="Installed plugin id.")
    plugin_version: str = Field(default="", description="Plugin version, or latest/default if omitted.")
    node_id: str = Field(default="sample_node", description="Node id to receive the sample payload.")


class ValidateGraphResponse(BaseModel):
    ok: bool = Field(description="True when compiler validation succeeded.")
    result: dict = Field(description="Runner compile diagnostics and plan summary.")
