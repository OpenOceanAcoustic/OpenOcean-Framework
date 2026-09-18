import { encodeJsonRequest } from '../blueprint/jsonInput';
import { apiFetch } from './runtime';
import { ensureOk } from './http';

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
    body: encodeJsonRequest({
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
    method: 'PUT', headers: { 'Content-Type': 'application/json' }, body: encodeJsonRequest({ breakpoints }),
  });
  await ensureOk(response, 'debug breakpoint update failed');
  return response.json() as Promise<DebugStatusResponse>;
}

export async function setDebugWatches(debugSessionId: string, watches: DebugWatchRequest[]): Promise<DebugStatusResponse> {
  const response = await apiFetch(`/api/debug/${encodeURIComponent(debugSessionId)}/watches`, {
    method: 'PUT', headers: { 'Content-Type': 'application/json' }, body: encodeJsonRequest({ watches }),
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
