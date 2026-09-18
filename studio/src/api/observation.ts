import { encodeJsonRequest } from '../blueprint/jsonInput';
import { apiFetch } from './runtime';
import { ensureOk } from './http';

export interface EventsResponse {
  ok: boolean;
  run_id: string;
  event_count: number;
  dropped_count: number;
  next_sequence: number;
  exhausted: boolean;
  events: Array<Record<string, unknown>>;
}

export interface StructuredContentResponse {
  ok: boolean;
  path: string;
  data: Record<string, unknown>;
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

export async function getEvents(
  runId: string,
  sequence = 0,
  limit = 500,
  signal?: AbortSignal,
): Promise<EventsResponse> {
  const params = new URLSearchParams({ sequence: String(sequence), limit: String(Math.min(1000, Math.max(1, limit))) });
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/events?${params}`, {
    signal,
  });
  await ensureOk(response, 'run events failed');
  return response.json() as Promise<EventsResponse>;
}

export async function getSnapshot(runId: string): Promise<StructuredContentResponse> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/snapshot`);
  await ensureOk(response, 'snapshot read failed');
  return response.json() as Promise<StructuredContentResponse>;
}

export async function getReport(runId: string): Promise<FileContentResponse> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/report`);
  await ensureOk(response, 'report read failed');
  return response.json() as Promise<FileContentResponse>;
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
    body: encodeJsonRequest(event),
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

export async function getOutputPreview(runId: string, outputId: string, signal?: AbortSignal): Promise<StructuredContentResponse> {
  const params = new URLSearchParams({ output_id: outputId });
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/preview?${params}`, { signal });
  await ensureOk(response, 'preview read failed');
  return response.json() as Promise<StructuredContentResponse>;
}
