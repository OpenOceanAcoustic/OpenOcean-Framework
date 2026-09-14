import { encodeJsonRequest } from '../blueprint/jsonInput';
import { apiFetch } from './runtime';
import type { components } from './generated';
import { ensureOk } from './http';

export interface SessionResponse {
  ok: boolean;
  session_id: string;
  graph_revision: number;
  lifecycle: string;
  active_run_id: string;
}

export interface GraphResponse {
  ok: boolean;
  session_id: string;
  graph_revision: number;
  graph: OpenOceanGraph;
}

export interface BlueprintDocument {
  format: 'openocean.blueprint_document';
  format_version: number;
  revision: number;
  content_digest: string;
  graph: OpenOceanGraph;
  node_payloads: Record<string, unknown>;
  parameters: Record<string, unknown>;
}

export interface BlueprintDocumentResponse extends GraphResponse {
  blueprint_document: BlueprintDocument;
}

export interface OpenOceanGraph {
  id: string;
  execution_model?: 'dataflow' | 'hybrid_token';
  metadata?: {
    name?: string;
    version?: number;
    description?: string;
    ui?: Record<string, unknown>;
  };
  nodes?: OpenOceanGraphNode[];
  edges?: OpenOceanGraphEdge[];
  subgraphs?: unknown[];
}

export interface OpenOceanGraphNode {
  id: string;
  manifest_node_id?: string;
  plugin_id?: string;
  plugin_version?: string;
  kind?: string;
  executor_kind?: string;
  display_name?: string;
  inputs?: OpenOceanGraphPort[];
  outputs?: OpenOceanGraphPort[];
  payload?: unknown;
  metadata?: {
    position_x?: number;
    position_y?: number;
    comment?: string;
    ui?: Record<string, unknown>;
  };
  [key: string]: unknown;
}

export interface OpenOceanGraphPort {
  id: string;
  display_name?: string;
  direction?: string;
  kind?: string;
  schema_id?: string;
  type_id?: string;
  contract_version?: number;
}

export interface OpenOceanGraphEdge {
  id: string;
  kind?: 'data' | 'exec' | 'event' | string;
  from_node_id?: string;
  to_node_id?: string;
  from_pin_id?: string;
  to_pin_id?: string;
  source_node?: string;
  target_node?: string;
  source?: string;
  target?: string;
  source_pin?: string;
  target_pin?: string;
  field_bindings?: unknown[];
  [key: string]: unknown;
}

export interface ValidateGraphResponse {
  ok: boolean;
  result: Record<string, unknown>;
}

export interface NodeTemplateResponse {
  ok: boolean;
  template_count: number;
  templates: BlueprintNodeTemplate[];
}

export interface BlueprintNodeTemplate {
  node_template_id: string;
  manifest_node_id: string;
  display_name: string;
  plugin_display_name: string;
  plugin_id: string;
  plugin_version: string;
  package_execution_kind?: components['schemas']['BlueprintNodeTemplate']['package_execution_kind'];
  category: 'algorithm' | 'adapter' | 'output' | 'language' | 'compatibility' | string;
  node_role: 'algorithm' | 'adapter' | 'source' | 'sink' | 'visualization' | string;
  activation_mode?: 'exec_action' | 'pure_data' | string;
  flow_node_kind?: string;
  target_asset_id?: string;
  interface_method_id?: string;
  adapter_source_schema_id: string;
  adapter_target_schema_id: string;
  adapter_lossless: boolean;
  adapter_deterministic: boolean;
  adapter_stateful: boolean;
  adapter_streaming: boolean;
  sockets: BlueprintSocketDescriptor[];
}

export interface BlueprintSocketDescriptor {
  path?: (string | number)[];
  default_data?: unknown;
  has_default?: boolean;
  handle_id?: string;
  socket_id: string;
  field_path: string;
  node_template_id: string;
  pin_id: string;
  direction: 'input' | 'output';
  socket_kind?: 'data' | 'exec' | 'parameter' | string;
  schema_version?: string;
  min?: number | null;
  max?: number | null;
  role?: string;
  schema_id: string;
  type_id: string;
  value_type: string;
  unit: string;
  shape: number[];
  semantic_tags: string[];
  required: boolean;
  widget: string;
  enum_values: string[];
  default_value: string;
  connectable: boolean;
  group: string;
  importance: string;
  display_name: string;
  description: string;
  outcome_id?: string;
  outcome_class?: 'success' | 'control' | 'failure' | 'cancellation' | string;
  terminal_allowed?: boolean;
  default_route?: 'graph_failed' | 'activation_complete' | 'explicit_connection_required' | string;
}

export interface AdapterRecommendation {
  node_template_id: string;
  plugin_id: string;
  plugin_version: string;
  manifest_node_id: string;
  display_name: string;
  source_schema_id: string;
  target_schema_id: string;
  lossless: boolean;
  deterministic: boolean;
  stateful: boolean;
  streaming: boolean;
}

export interface ConnectionCandidate {
  source_pin_id: string; source_path: (string | number)[]; target_pin_id: string; target_path: (string | number)[];
  status: string;
}

export interface GraphMutationResponse {
  ok: boolean;
  session_id: string;
  graph_revision: number;
  created_node_id?: string;
  created_edge_id?: string;
  updated_node_id?: string;
  affected_binding_count?: number;
  connection_candidates?: ConnectionCandidate[];
  graph: OpenOceanGraph;
}

export async function createSession(sessionId: string): Promise<SessionResponse> {
  const response = await apiFetch('/api/sessions', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ session_id: sessionId }),
  });
  await ensureOk(response, 'session create failed');
  return response.json() as Promise<SessionResponse>;
}

export async function loadInstalledSample(
  sessionId: string,
  pluginId: string,
  pluginVersion: string,
): Promise<SessionResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/load-installed-sample`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({
      plugin_id: pluginId,
      plugin_version: pluginVersion,
      node_id: 'sample_node',
    }),
  });
  await ensureOk(response, 'load installed sample failed');
  return response.json() as Promise<SessionResponse>;
}

export async function getGraph(sessionId: string): Promise<GraphResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph`);
  await ensureOk(response, 'graph export failed');
  return response.json() as Promise<GraphResponse>;
}

export async function getBlueprintDocument(sessionId: string): Promise<BlueprintDocumentResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/blueprint`);
  await ensureOk(response, 'Blueprint document export failed');
  return response.json() as Promise<BlueprintDocumentResponse>;
}

export async function applyGraphPatch(
  sessionId: string,
  operations: Array<Record<string, unknown>>,
  expectedRevision?: number,
): Promise<SessionResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph`, {
    method: 'PATCH',
    headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ operations, ...(expectedRevision === undefined ? {} : { expected_revision: expectedRevision }) }),
  });
  await ensureOk(response, 'graph patch failed');
  return response.json() as Promise<SessionResponse>;
}

export async function createSocketControl(
  sessionId: string,
  request: {
    target_node_id: string;
    target_pin_id: string;
    target_path: (string | number)[];
    control_kind?: string;
    value?: unknown;
  },
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/socket-control`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest(request),
  });
  await ensureOk(response, 'socket control create failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function createSocketSink(
  sessionId: string,
  request: {
    source_node_id: string;
    source_pin_id: string;
    source_path: (string | number)[];
    sink_kind: 'save_json' | 'save_artifact' | 'plot_preview';
    path?: string;
  },
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/socket-sink`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest(request),
  });
  await ensureOk(response, 'socket sink create failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function validateGraph(sessionId: string): Promise<ValidateGraphResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/validate`, {
    method: 'POST',
  });
  await ensureOk(response, 'graph validate failed');
  return response.json() as Promise<ValidateGraphResponse>;
}

export async function listNodeTemplates(signal?: AbortSignal): Promise<NodeTemplateResponse> {
  const response = await apiFetch('/api/blueprint/node-templates', { signal });
  await ensureOk(response, 'node template list failed');
  return response.json() as Promise<NodeTemplateResponse>;
}

export async function recommendAdapters(
  sourceSchemaId: string, targetSchemaId: string,
): Promise<{ ok: boolean; recommendation_count: number; recommendations: AdapterRecommendation[] }> {
  const query = new URLSearchParams({ source_schema_id: sourceSchemaId, target_schema_id: targetSchemaId });
  const response = await apiFetch(`/api/blueprint/adapter-recommendations?${query.toString()}`);
  await ensureOk(response, 'adapter recommendation failed');
  return response.json() as Promise<{ ok: boolean; recommendation_count: number; recommendations: AdapterRecommendation[] }>;
}

export interface NodeTemplateReference {
  plugin_id: string; plugin_version: string; manifest_node_id: string; target_asset_id?: string;
}
export async function createNodeFromTemplate(
  sessionId: string, template: NodeTemplateReference, positionX: number, positionY: number,
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/nodes`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ template, position_x: positionX, position_y: positionY }),
  });
  await ensureOk(response, 'plugin node create failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function setGraphExecutionModel(
  sessionId: string,
  executionModel: 'dataflow' | 'hybrid_token',
  expectedRevision?: number,
): Promise<BlueprintDocumentResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/execution-model`, {
    method: 'PUT', headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({
      execution_model: executionModel,
      ...(expectedRevision === undefined ? {} : { expected_revision: expectedRevision }),
    }),
  });
  await ensureOk(response, 'execution model update failed');
  return response.json() as Promise<BlueprintDocumentResponse>;
}

export async function createFlowNode(
  sessionId: string, kind: string, positionX: number, positionY: number,
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/flow-nodes`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ kind, position_x: positionX, position_y: positionY }),
  });
  await ensureOk(response, 'flow node create failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function connectExecSockets(
  sessionId: string,
  request: { source_node_id: string; source_pin_id: string; target_node_id: string; target_pin_id: string },
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/exec-connections`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest(request),
  });
  await ensureOk(response, 'execution socket connection failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function connectBlueprintSockets(
  sessionId: string, request: { source_node_id: string; source_pin_id: string; source_path: (string | number)[]; target_node_id: string; target_pin_id: string; target_path: (string | number)[] },
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/connections`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: encodeJsonRequest(request),
  });
  await ensureOk(response, 'socket connection failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function connectCompatibleFields(
  sessionId: string, sourceNodeId: string, targetNodeId: string,
  expectedRevision?: number, selectedConnections: ConnectionCandidate[] = [],
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/connections/compatible`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ source_node_id: sourceNodeId, target_node_id: targetNodeId,
      expected_revision: expectedRevision, selected_connections: selectedConnections }),
  });
  await ensureOk(response, 'compatible field connection failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function removeBlueprintConnection(
  sessionId: string, edgeId: string,
): Promise<GraphMutationResponse> {
  const response = await apiFetch(
    `/api/sessions/${encodeURIComponent(sessionId)}/graph/connections/${encodeURIComponent(edgeId)}`,
    { method: 'DELETE' },
  );
  await ensureOk(response, 'connection delete failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function updateNodeFieldValue(
  sessionId: string, nodeId: string, pinId: string, fieldPath: readonly (string | number)[], value: unknown,
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/nodes/${encodeURIComponent(nodeId)}/fields`, {
    method: 'PUT', headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ pin_id: pinId, path: fieldPath, value }),
  });
  await ensureOk(response, 'node field update failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function updatePluginReference(sessionId: string, nodeId: string,
  template: NodeTemplateReference, expectedRevision: number): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/nodes/${encodeURIComponent(nodeId)}/plugin-reference`, {
    method: 'PUT', headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ template, expected_revision: expectedRevision }),
  });
  await ensureOk(response, '插件引用更新失败，请检查版本冲突或接口变化');
  return response.json() as Promise<GraphMutationResponse>;
}
