import { apiFetch } from './runtime';
import type { components } from './generated';

export type ContractEndpoint = components['schemas']['ContractEndpoint'];

export type ServiceContract = components['schemas']['ContractResponse'];

export async function fetchContract(signal?: AbortSignal): Promise<ServiceContract> {
  const response = await apiFetch('/api/contract', { signal });
  await ensureOk(response, 'contract request failed');
  return response.json() as Promise<ServiceContract>;
}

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
  id: string;
  display_name?: string;
  display_order?: number;
  type?: string;
  required?: boolean;
  default_value?: string;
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
  graph_json: OpenOceanGraph;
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
  blueprint_document_json: BlueprintDocument;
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

export interface RunResponse {
  ok: boolean;
  run_id: string;
  session_id: string;
  lifecycle: string;
  snapshot_path: string;
  report_path: string;
  result: Record<string, unknown> | null;
  status: Record<string, unknown> | null;
}

export interface EventsResponse {
  ok: boolean;
  run_id: string;
  event_count: number;
  dropped_count: number;
  next_sequence: number;
  events: Array<Record<string, unknown>>;
}

export interface FileContentResponse {
  ok: boolean;
  path: string;
  content: string;
}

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
  field_path: string;
}

export interface SimulationStatusResponse {
  ok: boolean;
  run_id: string;
  processed_events: number;
  emitted_events: number;
  pending_events: number;
  current_time_ns: number | null;
}

export interface DebugStatusResponse {
  ok: boolean;
  debug_session_id: string;
  debug: Record<string, unknown>;
}

export interface DebugBreakpointRequest {
  breakpoint_id: string;
  kind: 'before_node' | 'after_node' | 'event';
  asset_id?: string;
  call_site_path?: string;
  node_id?: string;
  interface_asset_id?: string;
  method_id?: string;
}

export interface DebugWatchRequest {
  watch_id: string;
  kind: 'node_input' | 'node_output' | 'callable_parameter' | 'callable_return' | 'state_cell' | 'event_payload';
  asset_id?: string;
  call_site_path?: string;
  node_id?: string;
  pin_id?: string;
  field_path?: string;
  state_id?: string;
  interface_asset_id?: string;
  method_id?: string;
}

export interface TraceSummaryResponse {
  ok: boolean;
  run_id: string;
  summary: {
    format_version: number;
    event_count: number;
    critical_event_count: number;
    telemetry_event_count: number;
    dropped_telemetry_events: number;
    filtered_events: number;
    rejected_critical_events: number;
    file_size_bytes: number;
    payload_digest: string;
  };
}

export interface TraceEventPage {
  ok: boolean;
  run_id: string;
  summary: TraceSummaryResponse['summary'];
  events: Array<Record<string, unknown>>;
  next_sequence: number;
  exhausted: boolean;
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
    language: Record<string, unknown>;
  };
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
  adapter_source_schema_id: string;
  adapter_target_schema_id: string;
  adapter_lossless: boolean;
  adapter_deterministic: boolean;
  adapter_stateful: boolean;
  adapter_streaming: boolean;
  sockets: BlueprintSocketDescriptor[];
}

export interface BlueprintSocketDescriptor {
  socket_id: string;
  node_template_id: string;
  pin_id: string;
  field_path: string;
  direction: 'input' | 'output';
  socket_kind?: 'data' | 'exec' | string;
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

export interface GraphMutationResponse {
  ok: boolean;
  session_id: string;
  graph_revision: number;
  created_node_id?: string;
  created_edge_id?: string;
  updated_node_id?: string;
  affected_binding_count?: number;
  graph_json: OpenOceanGraph;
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
    body: JSON.stringify({ apkg_path: apkgPath }),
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

export async function createSession(sessionId: string): Promise<SessionResponse> {
  const response = await apiFetch('/api/sessions', {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ session_id: sessionId }),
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
    body: JSON.stringify({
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
    body: JSON.stringify({ operations, ...(expectedRevision === undefined ? {} : { expected_revision: expectedRevision }) }),
  });
  await ensureOk(response, 'graph patch failed');
  return response.json() as Promise<SessionResponse>;
}

export async function createSocketControl(
  sessionId: string,
  request: {
    target_node_id: string;
    target_pin_id: string;
    target_field: string;
    control_kind?: string;
    value?: unknown;
  },
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/socket-control`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(request),
  });
  await ensureOk(response, 'socket control create failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function createSocketSink(
  sessionId: string,
  request: {
    source_node_id: string;
    source_pin_id: string;
    source_field: string;
    sink_kind: 'save_json' | 'save_artifact' | 'plot_preview';
    path?: string;
  },
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/socket-sink`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(request),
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

export async function startRun(
  sessionId: string,
  runId: string,
  workflowName: string,
): Promise<RunResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/runs`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({
      run_id: runId,
      workflow_name: workflowName,
      write_report: true,
      write_trace: true,
    }),
  });
  await ensureOk(response, 'run start failed');
  return response.json() as Promise<RunResponse>;
}

export async function getRun(runId: string, signal?: AbortSignal): Promise<RunResponse> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}`, { signal });
  await ensureOk(response, 'run status failed');
  return response.json() as Promise<RunResponse>;
}

export async function getEvents(
  runId: string,
  sequence = 0,
  signal?: AbortSignal,
): Promise<EventsResponse> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/events?sequence=${sequence}`, {
    signal,
  });
  await ensureOk(response, 'run events failed');
  return response.json() as Promise<EventsResponse>;
}

export async function getSnapshot(runId: string): Promise<FileContentResponse> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/snapshot`);
  await ensureOk(response, 'snapshot read failed');
  return response.json() as Promise<FileContentResponse>;
}

export async function getReport(runId: string): Promise<FileContentResponse> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/report`);
  await ensureOk(response, 'report read failed');
  return response.json() as Promise<FileContentResponse>;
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

export async function buildPluginPackage(
  packageName: string, packageSpec: Record<string, unknown>,
): Promise<{ ok: boolean; package_path: string; builder_stdout: string }> {
  const response = await apiFetch('/api/plugins/build', {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ package_name: packageName, package_spec: packageSpec }),
  });
  await ensureOk(response, 'plugin package build failed');
  return response.json() as Promise<{ ok: boolean; package_path: string; builder_stdout: string }>;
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

export async function createNodeFromTemplate(
  sessionId: string, templateId: string, positionX: number, positionY: number,
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/nodes`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ template_id: templateId, position_x: positionX, position_y: positionY }),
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
    body: JSON.stringify({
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
    body: JSON.stringify({ kind, position_x: positionX, position_y: positionY }),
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
    body: JSON.stringify(request),
  });
  await ensureOk(response, 'execution socket connection failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function connectBlueprintSockets(
  sessionId: string, request: Record<string, string>,
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/connections`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(request),
  });
  await ensureOk(response, 'socket connection failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function connectCompatibleFields(
  sessionId: string, sourceNodeId: string, targetNodeId: string,
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/connections/compatible`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ source_node_id: sourceNodeId, target_node_id: targetNodeId }),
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
  sessionId: string, nodeId: string, pinId: string, fieldPath: string, value: unknown,
): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/nodes/${encodeURIComponent(nodeId)}/fields`, {
    method: 'PUT', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ pin_id: pinId, field_path: fieldPath, value }),
  });
  await ensureOk(response, 'node field update failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function pauseRun(runId: string, reason = ''): Promise<RunResponse> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/pause`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ reason }),
  });
  await ensureOk(response, 'run pause failed');
  return response.json() as Promise<RunResponse>;
}

export async function cancelRun(runId: string): Promise<RunResponse> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/cancel`, { method: 'POST' });
  await ensureOk(response, 'run cancel failed');
  return response.json() as Promise<RunResponse>;
}

export async function resumeRun(runId: string, nextRunId?: string): Promise<RunResponse> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/resume`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ run_id: nextRunId, workflow_name: 'OpenOcean Studio resumed run', write_report: true }),
  });
  await ensureOk(response, 'run resume failed');
  return response.json() as Promise<RunResponse>;
}

export async function getSimulationStatus(runId: string, signal?: AbortSignal): Promise<SimulationStatusResponse> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/simulation`, { signal });
  await ensureOk(response, 'simulation status failed');
  return response.json() as Promise<SimulationStatusResponse>;
}

export async function submitSimulationEvent(runId: string, event: Record<string, unknown>): Promise<Record<string, unknown>> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/simulation/events`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(event),
  });
  await ensureOk(response, 'simulation event submit failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function closeSimulationInput(runId: string): Promise<Record<string, unknown>> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/simulation/close`, { method: 'POST' });
  await ensureOk(response, 'simulation input close failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function getTraceSummary(runId: string, signal?: AbortSignal): Promise<TraceSummaryResponse> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/trace/summary`, { signal });
  await ensureOk(response, 'trace summary failed');
  return response.json() as Promise<TraceSummaryResponse>;
}

export async function getTraceEvents(
  runId: string,
  afterSequence = 0,
  limit = 500,
  signal?: AbortSignal,
): Promise<TraceEventPage> {
  const params = new URLSearchParams({ after_sequence: String(afterSequence), limit: String(Math.min(1000, Math.max(1, limit))) });
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/trace?${params}`, { signal });
  await ensureOk(response, 'trace query failed');
  return response.json() as Promise<TraceEventPage>;
}

export async function createProject(projectRoot: string, name: string): Promise<ProjectResponse> {
  const response = await apiFetch('/api/projects', {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ project_root: projectRoot, name }),
  });
  await ensureOk(response, 'project create failed');
  return response.json() as Promise<ProjectResponse>;
}

export async function openProject(projectRoot: string): Promise<ProjectResponse> {
  const response = await apiFetch('/api/projects/open', {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ project_root: projectRoot, mode: 'read_write' }),
  });
  await ensureOk(response, 'project open failed');
  return response.json() as Promise<ProjectResponse>;
}

export async function createProjectAsset(
  projectId: string,
  request: { asset_type: ProjectAssetEntry['asset_type']; display_name: string; relative_path?: string; language?: Record<string, unknown> },
): Promise<Record<string, unknown>> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/assets`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(request),
  });
  await ensureOk(response, 'project asset create failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function deriveCompositePackage(
  projectId: string,
  pluginId: string,
  pluginVersion: string,
): Promise<{ ok: boolean; derivation: Record<string, unknown> }> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/composites/derive`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ plugin_id: pluginId, plugin_version: pluginVersion, author: 'OpenOcean Studio' }),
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
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(request),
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
    body: JSON.stringify({ project_id: projectId, asset_id: assetId }),
  });
  await ensureOk(response, 'asset session binding failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function listProjectNodeTemplates(projectId: string): Promise<NodeTemplateResponse> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/node-templates`);
  await ensureOk(response, 'project node templates failed');
  return response.json() as Promise<NodeTemplateResponse>;
}

export async function debugAction(
  debugSessionId: string,
  action: 'continue' | 'step-into' | 'step-over' | 'step-event',
): Promise<DebugStatusResponse> {
  const response = await apiFetch(`/api/debug/${encodeURIComponent(debugSessionId)}/${action}`, { method: 'POST' });
  await ensureOk(response, `debug ${action} failed`);
  return response.json() as Promise<DebugStatusResponse>;
}

export async function startDebugRun(
  sessionId: string,
  runId: string,
  debugSessionId: string,
  breakpoints: DebugBreakpointRequest[],
  watches: DebugWatchRequest[],
): Promise<DebugStatusResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/debug-runs`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({
      run_id: runId,
      workflow_name: 'OpenOcean Studio debug run',
      write_trace: true,
      debug_session_id: debugSessionId,
      breakpoints,
      watches,
    }),
  });
  await ensureOk(response, 'debug run start failed');
  return response.json() as Promise<DebugStatusResponse>;
}

export async function getDebugStatus(debugSessionId: string, signal?: AbortSignal): Promise<DebugStatusResponse> {
  const response = await apiFetch(`/api/debug/${encodeURIComponent(debugSessionId)}`, { signal });
  await ensureOk(response, 'debug status failed');
  return response.json() as Promise<DebugStatusResponse>;
}

export async function setDebugBreakpoints(debugSessionId: string, breakpoints: DebugBreakpointRequest[]): Promise<DebugStatusResponse> {
  const response = await apiFetch(`/api/debug/${encodeURIComponent(debugSessionId)}/breakpoints`, {
    method: 'PUT', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ breakpoints }),
  });
  await ensureOk(response, 'debug breakpoint update failed');
  return response.json() as Promise<DebugStatusResponse>;
}

export async function setDebugWatches(debugSessionId: string, watches: DebugWatchRequest[]): Promise<DebugStatusResponse> {
  const response = await apiFetch(`/api/debug/${encodeURIComponent(debugSessionId)}/watches`, {
    method: 'PUT', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ watches }),
  });
  await ensureOk(response, 'debug watch update failed');
  return response.json() as Promise<DebugStatusResponse>;
}

export async function getDebugCallStack(debugSessionId: string): Promise<DebugStatusResponse> {
  const response = await apiFetch(`/api/debug/${encodeURIComponent(debugSessionId)}/call-stack`);
  await ensureOk(response, 'debug call stack failed');
  return response.json() as Promise<DebugStatusResponse>;
}

export async function getDebugWatchValues(debugSessionId: string): Promise<DebugStatusResponse> {
  const response = await apiFetch(`/api/debug/${encodeURIComponent(debugSessionId)}/watch-values`);
  await ensureOk(response, 'debug watches failed');
  return response.json() as Promise<DebugStatusResponse>;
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
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ author }),
  });
  await ensureOk(response, 'project undo failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function redoProject(projectId: string, author = 'OpenOcean Studio'): Promise<Record<string, unknown>> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/transactions/redo`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ author }),
  });
  await ensureOk(response, 'project redo failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function getProjectHistory(projectId: string): Promise<ProjectHistoryResponse> {
  const response = await apiFetch(`/api/projects/${encodeURIComponent(projectId)}/transactions`);
  await ensureOk(response, 'project history failed');
  return response.json() as Promise<ProjectHistoryResponse>;
}

async function ensureOk(response: Response, prefix: string): Promise<void> {
  if (response.ok) return;
  let message = `${prefix}: ${response.status}`;
  try {
    const payload = (await response.json()) as { status?: { message?: string }; detail?: string };
    message = payload.status?.message ?? payload.detail ?? message;
  } catch {
    const text = await response.text().catch(() => '');
    if (text) message = `${message} ${text.slice(0, 240)}`;
  }
  throw new Error(message);
}


export async function updatePluginReference(sessionId: string, nodeId: string,
  templateId: string, expectedRevision: number): Promise<GraphMutationResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/nodes/${encodeURIComponent(nodeId)}/plugin-reference`, {
    method: 'PUT', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ template_id: templateId, expected_revision: expectedRevision }),
  });
  await ensureOk(response, '插件引用更新失败，请检查版本冲突或接口变化');
  return response.json() as Promise<GraphMutationResponse>;
}
