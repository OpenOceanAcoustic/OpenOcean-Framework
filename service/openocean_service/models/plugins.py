from __future__ import annotations

from typing import Any, Literal

from pydantic import BaseModel, Field


class InstallPluginRequest(BaseModel):
    apkg_path: str = Field(description="Absolute or service-accepted path to a compressed .apkg file or legacy directory package.")
    mode: Literal["reject", "replace"] = Field(
        default="reject",
        description="Reject an existing id/version or atomically replace it.",
    )


class BuildPluginRequest(BaseModel):
    package_name: str = Field(pattern=r"^[A-Za-z0-9_.-]{1,80}$")
    package_spec: dict[str, Any] = Field(description="Canonical openocean.plugin_package_spec.v1 JSON.")


class BuildPluginResponse(BaseModel):
    ok: bool
    package_path: str
    builder_stdout: str = ""


class PluginEntry(BaseModel):
    plugin_id: str = Field(description="Installed plugin id.")
    plugin_version: str = Field(description="Installed plugin version.")
    abi_version: str = Field(default="", description="Plugin ABI version.")
    package_digest: str = Field(default="", description="Installed package digest.")
    install_root: str = Field(default="", description="Plugin install root.")
    generation: int = Field(default=1, description="Registry generation.")


class PluginListResponse(BaseModel):
    ok: bool = Field(description="True when plugin listing succeeded.")
    packages: list[PluginEntry] = Field(description="Installed plugin packages.")
    package_count: int = Field(description="Number of installed packages.")


class PluginInstallResponse(BaseModel):
    ok: bool = Field(description="True when plugin installation succeeded.")
    plugin_id: str = Field(description="Installed plugin id.")
    plugin_version: str = Field(description="Installed plugin version.")
    abi_version: str = Field(default="", description="Plugin ABI version.")
    install_root: str = Field(default="", description="Install root.")
    generation: int = Field(default=0, description="Registry generation after install.")
    cleanup_warnings: list[dict[str, str]] = Field(default_factory=list, description="Installation receipt remains valid; these owned upload paths require cleanup reconciliation.")


class PluginRemovalResponse(BaseModel):
    ok: bool = Field(description="True when the package was atomically removed.")
    plugin_id: str
    plugin_version: str
    former_install_root: str = ""
    generation: int = Field(description="Registry generation after removal.")


class PluginInterfaceResponse(BaseModel):
    schema_id: str = Field(description="Payload schema id.")
    schema_version: str = Field(default="", description="Payload schema version.")
    interface_hash: str = Field(default="", description="Stable interface hash.")
    path: str = Field(default="", description="Interface metadata path relative to install root.")
    interface_json: dict[str, Any] = Field(default_factory=dict, description="Stable ABI interface metadata.")
    editor_payload: dict[str, Any] = Field(default_factory=dict, description="Editor-facing payload field metadata.")
    editor_yaml: str = Field(default="", description="YAML editor schema text for human-editable UI generation.")


class PluginInspectResponse(BaseModel):
    ok: bool = Field(description="True when plugin metadata was read.")
    plugin_id: str = Field(description="Installed plugin id.")
    plugin_version: str = Field(description="Installed plugin version.")
    install_root: str = Field(description="Plugin install root.")
    package_json: dict[str, Any] = Field(description="Installed package metadata.")
    manifest_json: dict[str, Any] = Field(description="Plugin manifest metadata.")
    interfaces: list[PluginInterfaceResponse] = Field(description="Payload interfaces exposed by this plugin.")
    sample_payload_json: dict[str, Any] = Field(
        default_factory=dict,
        description="Installed package sample/test payload used to seed UI controls.",
    )
    sample_payload_path: str = Field(default="", description="Sample payload path relative to install root.")


class CompositeInspectionResponse(BaseModel):
    ok: bool = True
    inspection: dict[str, Any] = Field(
        description="Immutable composite root asset, public port, dependency, and digest facts from C++."
    )


class CompositeDependencyGraphResponse(BaseModel):
    ok: bool = True
    dependency_graph: dict[str, Any] = Field(
        description="Exact recursively resolved package dependency graph from the Engine."
    )


class ValidateCompositeRequest(BaseModel):
    package_path: str = Field(min_length=1, description="Composite .apkg path accepted by AppHost.")
    profile: Literal["static", "install", "health", "smoke", "fault", "resource", "full"] = "static"


class CompositeValidationResponse(BaseModel):
    ok: bool = True
    validation: dict[str, Any] = Field(description="Versioned APKG validation report from C++.")


class CatalogDiagnostic(BaseModel):
    plugin_id: str
    plugin_version: str
    code: str
    message: str


class PluginCatalogResponse(BaseModel):
    ok: bool
    identity: list[list[str | int]] = Field(description="Opaque generation identity; consumers compare it as a whole.")
    packages: list[PluginEntry]
    diagnostics: list[CatalogDiagnostic]
