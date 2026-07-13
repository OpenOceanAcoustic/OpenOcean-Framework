export interface ContractEndpoint {
  method: string;
  path: string;
  purpose: string;
}

export interface ServiceContract {
  service_name: string;
  contract_version: string;
  endpoints: ContractEndpoint[];
  lifecycle_states: string[];
  run_controls: string[];
}

export async function fetchContract(signal?: AbortSignal): Promise<ServiceContract> {
  const response = await fetch('/api/contract', { signal });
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
    visibility?: string;
    importance?: string;
    widget?: string;
    connectable?: boolean;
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
  kind: 'node_input' | 'node_output' | 'callable_parameter' | 'callable_return' | 'state' | 'event_payload';
  asset_id?: string;
  call_site_path?: string;
  node_id?: string;
  pin_id?: string;
  field_path?: string;
  state_id?: string;
}

export interface TraceSummaryResponse {
  ok: boolean;
  run_id: string;
  event_count: number;
  dropped_count: number;
  channels: Record<string, number>;
  trace_digest?: string;
}

export interface TraceEventPage {
  ok: boolean;
  run_id: string;
  events: Array<Record<string, unknown>>;
  next_sequence: number;
  exhausted: boolean;
}

export interface ProjectResponse {
  ok: boolean;
  project_id: string;
  project_root?: string;
  read_only?: boolean;
  status?: Record<string, unknown>;
}

export interface ProjectAssetEntry {
  asset_id: string;
  relative_path: string;
  asset_type: string;
  display_name: string;
  document_digest: string;
  revision: number;
  deleted?: boolean;
}

export interface ProjectAssetListResponse {
  ok: boolean;
  project_id: string;
  assets: ProjectAssetEntry[];
}

export interface GraphMutationResponse {
  ok: boolean;
  session_id: string;
  graph_revision: number;
  created_node_id?: string;
  created_edge_id?: string;
  graph_json: OpenOceanGraph;
}

export async function listPlugins(signal?: AbortSignal): Promise<PluginListResponse> {
  const response = await fetch('/api/plugins', { signal });
  await ensureOk(response, 'plugin list failed');
  return response.json() as Promise<PluginListResponse>;
}

export async function installPlugin(apkgPath: string): Promise<PluginInstallResponse> {
  const response = await fetch('/api/plugins/install', {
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
  const response = await fetch('/api/plugins/install-upload', {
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
  const response = await fetch(
    `/api/plugins/${encodeURIComponent(pluginId)}/${encodeURIComponent(pluginVersion)}/inspect`,
    { signal },
  );
  await ensureOk(response, 'plugin inspect failed');
  return response.json() as Promise<PluginInspectResponse>;
}

export async function createSession(sessionId: string): Promise<SessionResponse> {
  const response = await fetch('/api/sessions', {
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
  const response = await fetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/load-installed-sample`, {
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
  const response = await fetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph`);
  await ensureOk(response, 'graph export failed');
  return response.json() as Promise<GraphResponse>;
}

export async function getBlueprintDocument(sessionId: string): Promise<BlueprintDocumentResponse> {
  const response = await fetch(`/api/sessions/${encodeURIComponent(sessionId)}/blueprint`);
  await ensureOk(response, 'Blueprint document export failed');
  return response.json() as Promise<BlueprintDocumentResponse>;
}

export async function applyGraphPatch(
  sessionId: string,
  operations: Array<Record<string, unknown>>,
): Promise<SessionResponse> {
  const response = await fetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph`, {
    method: 'PATCH',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ operations }),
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
  const response = await fetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/socket-control`, {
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
  const response = await fetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/socket-sink`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(request),
  });
  await ensureOk(response, 'socket sink create failed');
  return response.json() as Promise<GraphMutationResponse>;
}

export async function validateGraph(sessionId: string): Promise<ValidateGraphResponse> {
  const response = await fetch(`/api/sessions/${encodeURIComponent(sessionId)}/graph/validate`, {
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
  const response = await fetch(`/api/sessions/${encodeURIComponent(sessionId)}/runs`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({
      run_id: runId,
      workflow_name: workflowName,
      write_report: true,
    }),
  });
  await ensureOk(response, 'run start failed');
  return response.json() as Promise<RunResponse>;
}

export async function getRun(runId: string, signal?: AbortSignal): Promise<RunResponse> {
  const response = await fetch(`/api/runs/${encodeURIComponent(runId)}`, { signal });
  await ensureOk(response, 'run status failed');
  return response.json() as Promise<RunResponse>;
}

export async function getEvents(
  runId: string,
  sequence = 0,
  signal?: AbortSignal,
): Promise<EventsResponse> {
  const response = await fetch(`/api/runs/${encodeURIComponent(runId)}/events?sequence=${sequence}`, {
    signal,
  });
  await ensureOk(response, 'run events failed');
  return response.json() as Promise<EventsResponse>;
}

export async function getSnapshot(runId: string): Promise<FileContentResponse> {
  const response = await fetch(`/api/runs/${encodeURIComponent(runId)}/snapshot`);
  await ensureOk(response, 'snapshot read failed');
  return response.json() as Promise<FileContentResponse>;
}

export async function getReport(runId: string): Promise<FileContentResponse> {
  const response = await fetch(`/api/runs/${encodeURIComponent(runId)}/report`);
  await ensureOk(response, 'report read failed');
  return response.json() as Promise<FileContentResponse>;
}

export async function pauseRun(runId: string, reason = ''): Promise<RunResponse> {
  const response = await fetch(`/api/runs/${encodeURIComponent(runId)}/pause`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ reason }),
  });
  await ensureOk(response, 'run pause failed');
  return response.json() as Promise<RunResponse>;
}

export async function cancelRun(runId: string): Promise<RunResponse> {
  const response = await fetch(`/api/runs/${encodeURIComponent(runId)}/cancel`, { method: 'POST' });
  await ensureOk(response, 'run cancel failed');
  return response.json() as Promise<RunResponse>;
}

export async function resumeRun(runId: string, nextRunId?: string): Promise<RunResponse> {
  const response = await fetch(`/api/runs/${encodeURIComponent(runId)}/resume`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify({ run_id: nextRunId, workflow_name: 'OpenOcean Studio resumed run', write_report: true }),
  });
  await ensureOk(response, 'run resume failed');
  return response.json() as Promise<RunResponse>;
}

export async function getSimulationStatus(runId: string, signal?: AbortSignal): Promise<SimulationStatusResponse> {
  const response = await fetch(`/api/runs/${encodeURIComponent(runId)}/simulation`, { signal });
  await ensureOk(response, 'simulation status failed');
  return response.json() as Promise<SimulationStatusResponse>;
}

export async function submitSimulationEvent(runId: string, event: Record<string, unknown>): Promise<Record<string, unknown>> {
  const response = await fetch(`/api/runs/${encodeURIComponent(runId)}/simulation/events`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(event),
  });
  await ensureOk(response, 'simulation event submit failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function closeSimulationInput(runId: string): Promise<Record<string, unknown>> {
  const response = await fetch(`/api/runs/${encodeURIComponent(runId)}/simulation/close`, { method: 'POST' });
  await ensureOk(response, 'simulation input close failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function getTraceSummary(runId: string, signal?: AbortSignal): Promise<TraceSummaryResponse> {
  const response = await fetch(`/api/runs/${encodeURIComponent(runId)}/trace/summary`, { signal });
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
  const response = await fetch(`/api/runs/${encodeURIComponent(runId)}/trace?${params}`, { signal });
  await ensureOk(response, 'trace query failed');
  return response.json() as Promise<TraceEventPage>;
}

export async function debugAction(
  debugSessionId: string,
  action: 'continue' | 'step-into' | 'step-over' | 'step-event',
): Promise<DebugStatusResponse> {
  const response = await fetch(`/api/debug/${encodeURIComponent(debugSessionId)}/${action}`, { method: 'POST' });
  await ensureOk(response, `debug ${action} failed`);
  return response.json() as Promise<DebugStatusResponse>;
}

export async function getDebugCallStack(debugSessionId: string): Promise<DebugStatusResponse> {
  const response = await fetch(`/api/debug/${encodeURIComponent(debugSessionId)}/call-stack`);
  await ensureOk(response, 'debug call stack failed');
  return response.json() as Promise<DebugStatusResponse>;
}

export async function getDebugWatchValues(debugSessionId: string): Promise<DebugStatusResponse> {
  const response = await fetch(`/api/debug/${encodeURIComponent(debugSessionId)}/watch-values`);
  await ensureOk(response, 'debug watches failed');
  return response.json() as Promise<DebugStatusResponse>;
}

export async function getProject(projectId: string): Promise<ProjectResponse> {
  const response = await fetch(`/api/projects/${encodeURIComponent(projectId)}`);
  await ensureOk(response, 'project status failed');
  return response.json() as Promise<ProjectResponse>;
}

export async function listProjectAssets(projectId: string, includeDeleted = false): Promise<ProjectAssetListResponse> {
  const response = await fetch(`/api/projects/${encodeURIComponent(projectId)}/assets?include_deleted=${includeDeleted}`);
  await ensureOk(response, 'project asset list failed');
  return response.json() as Promise<ProjectAssetListResponse>;
}

export async function undoProject(projectId: string, author = 'OpenOcean Studio'): Promise<Record<string, unknown>> {
  const response = await fetch(`/api/projects/${encodeURIComponent(projectId)}/transactions/undo`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ author }),
  });
  await ensureOk(response, 'project undo failed');
  return response.json() as Promise<Record<string, unknown>>;
}

export async function redoProject(projectId: string, author = 'OpenOcean Studio'): Promise<Record<string, unknown>> {
  const response = await fetch(`/api/projects/${encodeURIComponent(projectId)}/transactions/redo`, {
    method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify({ author }),
  });
  await ensureOk(response, 'project redo failed');
  return response.json() as Promise<Record<string, unknown>>;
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
