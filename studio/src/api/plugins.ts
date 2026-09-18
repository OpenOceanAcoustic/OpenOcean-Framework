import { encodeJsonRequest } from '../blueprint/jsonInput';
import { apiFetch } from './runtime';
import { ensureOk } from './http';

export interface PluginEntry {
  plugin_id: string;
  plugin_version: string;
  abi_version: string;
  package_digest: string;
  install_root: string;
  generation: number;
}

export interface PluginListResponse {
  ok: boolean;
  packages: PluginEntry[];
  package_count: number;
}

export interface PluginInstallResponse {
  ok: boolean;
  plugin_id: string;
  plugin_version: string;
  abi_version: string;
  install_root: string;
  generation: number;
}

export interface PluginPayloadField {
  path?: (string | number)[];
  has_default?: boolean;
  default_data?: unknown;
  id: string;
  display_name?: string;
  display_order?: number;
  type?: string;
  required?: boolean;
  default_value?: string;
  default_value_object?: unknown;
  unit?: string;
  description?: string;
  enum_values?: string[];
  editor?: {
    display_order?: number;
    display_name?: string;
    group?: string;
    parent_path?: string;
    visibility?: string;
    importance?: string;
    widget?: string;
    connectable?: boolean;
    [key: string]: unknown;
  };
}

export interface PluginPayloadGroup {
  path: string;
  parent_path?: string;
  display_name?: string;
  display_order?: number;
  description?: string;
  editor?: {
    importance?: string;
    expansion?: 'auto' | 'expanded' | 'collapsed' | string;
    [key: string]: unknown;
  };
}

export interface PluginInterfaceMetadata {
  schema_id: string;
  schema_version: string;
  interface_hash: string;
  path: string;
  interface_json: {
    canonical_schema?: {
      contract_package_closure?: string[];
      fields?: PluginPayloadField[];
    };
    [key: string]: unknown;
  };
  editor_payload: {
    fields?: PluginPayloadField[];
    groups?: PluginPayloadGroup[];
    description?: string;
    [key: string]: unknown;
  };
  editor_yaml?: string;
}

export interface PluginInspectResponse {
  ok: boolean;
  plugin_id: string;
  plugin_version: string;
  install_root: string;
  package_json: Record<string, unknown>;
  manifest_json: {
    name?: string;
    nodes?: Array<{
      id?: string;
      display_name?: string;
      input_schemas?: string[];
      output_schemas?: string[];
      provided_capabilities?: string[];
    }>;
    [key: string]: unknown;
  };
  interfaces: PluginInterfaceMetadata[];
  sample_payload_json?: Record<string, unknown>;
  sample_payload_path?: string;
}

export async function listPlugins(signal?: AbortSignal): Promise<PluginListResponse> {
  const response = await apiFetch('/api/plugins', { signal });
  await ensureOk(response, 'plugin list failed');
  return response.json() as Promise<PluginListResponse>;
}

export async function installPlugin(apkgPath: string): Promise<PluginInstallResponse> {
  const response = await apiFetch('/api/plugins/install', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ apkg_path: apkgPath }),
  });
  await ensureOk(response, 'plugin install failed');
  return response.json() as Promise<PluginInstallResponse>;
}

export async function uploadPlugin(files: FileList): Promise<PluginInstallResponse> {
  const form = new FormData();
  Array.from(files).forEach((file) => {
    const relativePath = (file as File & { webkitRelativePath?: string }).webkitRelativePath || file.name;
    form.append('files', file, relativePath);
  });
  const response = await apiFetch('/api/plugins/install-upload', {
    method: 'POST',
    body: form,
  });
  await ensureOk(response, 'plugin upload install failed');
  return response.json() as Promise<PluginInstallResponse>;
}

export async function inspectPlugin(
  pluginId: string,
  pluginVersion: string,
  signal?: AbortSignal,
): Promise<PluginInspectResponse> {
  const response = await apiFetch(
    `/api/plugins/${encodeURIComponent(pluginId)}/${encodeURIComponent(pluginVersion)}/inspect`,
    { signal },
  );
  await ensureOk(response, 'plugin inspect failed');
  return response.json() as Promise<PluginInspectResponse>;
}

export async function buildPluginPackage(
  packageName: string, packageSpec: Record<string, unknown>,
): Promise<{ ok: boolean; package_path: string; builder_stdout: string }> {
  const response = await apiFetch('/api/plugins/build', {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ package_name: packageName, package_spec: packageSpec }),
  });
  await ensureOk(response, 'plugin package build failed');
  return response.json() as Promise<{ ok: boolean; package_path: string; builder_stdout: string }>;
}

export async function getPluginEditorDescription(pluginId: string, version: string, signal?: AbortSignal): Promise<PluginInspectResponse> {
  const response = await apiFetch(`/api/plugins/${encodeURIComponent(pluginId)}/${encodeURIComponent(version)}/editor`, { signal });
  await ensureOk(response, 'plugin editor metadata failed');
  return response.json();
}
