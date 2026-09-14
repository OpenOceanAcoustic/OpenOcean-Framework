import { encodeJsonRequest } from '../blueprint/jsonInput';
import { apiFetch } from './runtime';
import { ensureOk } from './http';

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

export async function startRun(
  sessionId: string,
  runId: string,
  workflowName: string,
): Promise<RunResponse> {
  const response = await apiFetch(`/api/sessions/${encodeURIComponent(sessionId)}/runs`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({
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

export async function pauseRun(runId: string, reason = ''): Promise<RunResponse> {
  const response = await apiFetch(`/api/runs/${encodeURIComponent(runId)}/pause`, {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: encodeJsonRequest({ reason }),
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
    body: encodeJsonRequest({ run_id: nextRunId, workflow_name: 'OpenOcean Studio resumed run', write_report: true }),
  });
  await ensureOk(response, 'run resume failed');
  return response.json() as Promise<RunResponse>;
}
