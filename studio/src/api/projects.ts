import { encodeJsonRequest } from '../blueprint/jsonInput';
import { apiFetch } from './runtime';
import type { BlueprintDocument, NodeTemplateResponse } from './authoring';
import { ensureOk } from './http';

export interface CompositeAssetFact {
  asset_path: string;
  asset_id: string;
  asset_type: string;
  content_digest: string;
  execution_digest: string;
}

export interface CompositePackageInspection {
  plugin_id: string;
  plugin_version: string;
  package_digest: string;
  root_asset_id: string;
  root_content_digest: string;
  root_execution_digest: string;
  max_call_depth: number;
  assets: CompositeAssetFact[];
  // Present on servers supporting immutable installed-asset visualization.
  asset_documents?: Record<string, {
    asset_id: string;
    display_name?: string;
    document: BlueprintDocument;
    language?: Record<string, unknown>;
  }>;
  public_bindings: Array<Record<string, unknown>>;
  dependencies: Array<Record<string, unknown>>;
}

export interface CompositeDependencyGraph {
  root: string;
  nodes: Array<{
    plugin_id: string;
    plugin_version: string;
    package_digest: string;
    interface_hash: string;
    composite: boolean;
    dependencies: string[];
  }>;
}

export interface CompositePublicPortBinding {
  public_pin_id: string;
  direction: 'input' | 'output';
  kind: 'data' | 'exec' | 'event';
  schema_id: string;
  type_id: string;
  internal_asset_id: string;
  internal_node_id: string;
  internal_pin_id: string;
  path: (string | number)[];
}

export interface ProjectResponse {
  ok: boolean;
  project: {
    project_id: string;
    name: string;
    root: string;
    mode: 'read_write' | 'read_only';
    journal_sequence: number;
    active_asset_count: number;
    autosave_healthy: boolean;
    autosave_error: string;
  };
}

export interface ProjectAssetEntry {
  asset_id: string;
  relative_path: string;
  asset_type: 'workflow_blueprint' | 'function_blueprint' | 'blueprint_interface';
  display_name: string;
  content_digest: string;
  revision: number;
  deleted?: boolean;
}

export type CallableKind = 'none' | 'pure_function' | 'procedure' | 'event_handler';
export interface FunctionParameter {
  id: string;
  direction: 'input' | 'output';
  schema_id: string;
  type_id: string;
  required: boolean;
  default_value?: unknown;
}
export interface FunctionSignature {
  kind: CallableKind;
  signature_id: string;
  version: number;
  parameters: FunctionParameter[];
}
export interface BlueprintLanguageContract {
  callable: FunctionSignature;
  state_cells: Array<{ id: string; schema_id: string; type_id: string; default_value: unknown; max_bytes: number }>;
  interface_methods: Array<{ method_id: string; kind: 'function' | 'event'; signature: FunctionSignature }>;
  interface_bindings: Array<{ interface_asset_id: string; method_id: string; implementation_asset_id: string }>;
}
export interface ProjectAssetViewState {
  viewport: { x: number; y: number; zoom: number };
  collapsed_groups: string[];
  expanded_nodes: string[];
  selected_node_id: string;
}

export interface ProjectAssetListResponse {
  ok: boolean;
  assets: ProjectAssetEntry[];
}

export interface ProjectHistoryResponse {
  ok: boolean;
  transactions: Array<{
    transaction_id: string;
    sequence: number;
    author: string;
    timestamp_utc_ms: number;
    relation: number;
    affected_assets: string[];
  }>;
}

export interface ProjectAssetResponse {
  ok: boolean;
  asset: {
    asset_id: string;
    asset_type: ProjectAssetEntry['asset_type'];
    display_name: string;
    document: BlueprintDocument;
    language: BlueprintLanguageContract;
  };
}

export async function inspectCompositePackage(
  pluginId: string,
  pluginVersion: string,
  signal?: AbortSignal,
): Promise<{ ok: boolean; inspection: CompositePackageInspection }> {
  const response = await apiFetch(
    `/api/plugins/${encodeURIComponent(pluginId)}/${encodeURIComponent(pluginVersion)}/composite`,
    { signal },
  );
  await ensureOk(response, 'composite package inspect failed');
  return response.json() as Promise<{ ok: boolean; inspection: CompositePackageInspection }>;
}

export async function getCompositeDependencyGraph(
  pluginId: string,
  pluginVersion: string,
  signal?: AbortSignal,
): Promise<{ ok: boolean; dependency_graph: CompositeDependencyGraph }> {
  const response = await apiFetch(
    `/api/plugins/${encodeURIComponent(pluginId)}/${encodeURIComponent(pluginVersion)}/composite/dependencies`,
    { signal },
  );
  await ensureOk(response, 'composite dependency graph failed');
  return response.json() as Promise<{ ok: boolean; dependency_graph: CompositeDependencyGraph }>;
}

export async function createProject(projectRoot: string, name: string): Promise<ProjectResponse> {
  const response = await apiFetch('/api/projects', {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ project_root: projectRoot, name }),
  });
  await ensureOk(response, 'project create failed');
  return response.json() as Promise<ProjectResponse>;
}

export async function openProject(projectRoot: string): Promise<ProjectResponse> {
  const response = await apiFetch('/api/projects/open', {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ project_root: projectRoot, mode: 'read_write' }),
  });
  await ensureOk(response, 'project open failed');
  return response.json() as Promise<ProjectResponse>;
}

export async function createProjectAsset(
  projectId: string,
  request: { asset_type: ProjectAssetEntry['asset_type']; display_name: string; relative_path?: string; language?: BlueprintLanguageContract },
): Promise<Record<string, unknown>> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/assets`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: encodeJsonRequest(request),
  });
  await ensureOk(response, 'project asset create failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function updateBlueprintLanguage(
  projectId: string,
  assetId: string,
  language: BlueprintLanguageContract,
  expectedRevision: number,
): Promise<Record<string, unknown>> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/assets/${encodeURIComponent(assetId)}/language`, {
    method: 'PUT', headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ language, expected_revision: expectedRevision, author: 'OpenOcean Studio' }),
  });
  await ensureOk(response, 'Blueprint function contract update failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function getProjectAssetViewState(projectId: string, assetId: string): Promise<ProjectAssetViewState> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/assets/${encodeURIComponent(assetId)}/view-state`);
  await ensureOk(response, 'project asset view state read failed');
  const payload = await response.json() as { state: ProjectAssetViewState };
  return payload.state;
}

export async function putProjectAssetViewState(
  projectId: string,
  assetId: string,
  state: ProjectAssetViewState,
): Promise<ProjectAssetViewState> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/assets/${encodeURIComponent(assetId)}/view-state`, {
    method: 'PUT', headers: { 'Content-Type': 'application/json' }, body: encodeJsonRequest(state),
  });
  await ensureOk(response, 'project asset view state write failed');
  const payload = await response.json() as { state: ProjectAssetViewState };
  return payload.state;
}

export async function deriveCompositePackage(
  projectId: string,
  pluginId: string,
  pluginVersion: string,
): Promise<{ ok: boolean; derivation: Record<string, unknown> }> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/composites/derive`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ plugin_id: pluginId, plugin_version: pluginVersion, author: 'OpenOcean Studio' }),
  });
  await ensureOk(response, 'composite package derivation failed');
  return response.json() as Promise<{ ok: boolean; derivation: Record<string, unknown> }>;
}

export async function buildCompositePackage(
  projectId: string,
  request: {
    source_plugin_id?: string;
    source_plugin_version?: string;
    project_root_asset_id?: string;
    plugin_id: string;
    plugin_version: string;
    display_name: string;
    output_path: string;
    bundle_dependencies: boolean;
    public_bindings?: CompositePublicPortBinding[];
  },
): Promise<{ ok: boolean; build: Record<string, unknown> }> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/composites/build`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: encodeJsonRequest(request),
  });
  await ensureOk(response, 'composite package build failed');
  return response.json() as Promise<{ ok: boolean; build: Record<string, unknown> }>;
}

export async function getProjectAsset(projectId: string, assetId: string): Promise<ProjectAssetResponse> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/assets/${encodeURIComponent(assetId)}`);
  await ensureOk(response, 'project asset read failed');
  return response.json() as Promise<ProjectAssetResponse>;
}

export async function bindSessionToAsset(sessionId: string, projectId: string, assetId: string): Promise<Record<string, unknown>> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/asset-binding`, {
    method: 'PUT', headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ project_id: projectId, asset_id: assetId }),
  });
  await ensureOk(response, 'asset session binding failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function listProjectNodeTemplates(projectId: string): Promise<NodeTemplateResponse> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/node-templates`);
  await ensureOk(response, 'project node templates failed');
  return response.json() as Promise<NodeTemplateResponse>;
}

export async function getProject(projectId: string): Promise<ProjectResponse> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}`);
  await ensureOk(response, 'project status failed');
  return response.json() as Promise<ProjectResponse>;
}

export async function listProjectAssets(projectId: string, includeDeleted = false): Promise<ProjectAssetListResponse> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/assets?include_deleted=${includeDeleted}`);
  await ensureOk(response, 'project asset list failed');
  return response.json() as Promise<ProjectAssetListResponse>;
}

export async function undoProject(projectId: string, author = 'OpenOcean Studio'): Promise<Record<string, unknown>> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/transactions/undo`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: encodeJsonRequest({ author }),
  });
  await ensureOk(response, 'project undo failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function redoProject(projectId: string, author = 'OpenOcean Studio'): Promise<Record<string, unknown>> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/transactions/redo`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: encodeJsonRequest({ author }),
  });
  await ensureOk(response, 'project redo failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function getProjectHistory(projectId: string): Promise<ProjectHistoryResponse> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/transactions`);
  await ensureOk(response, 'project history failed');
  return response.json() as Promise<ProjectHistoryResponse>;
}
