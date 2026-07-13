from __future__ import annotations

from typing import Any

from pydantic import BaseModel, Field


class InstallPluginRequest(BaseModel):
    apkg_path: str = Field(description="Absolute or service-accepted path to a compressed .apkg file or legacy directory package.")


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
