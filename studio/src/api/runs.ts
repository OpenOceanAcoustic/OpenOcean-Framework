import { encodeJsonRequest } from '../blueprint/jsonInput';
import { apiFetch } from './runtime';
import { ensureOk } from './http';

type ObservationFields = Pick<import('./generated').components['schemas']['RunResponse'],
  'confirmed_lifecycle' | 'connection_state' | 'reconciliation_state' | 'reconciliation_attempts' |
  'observation_error' | 'request_id' | 'host_generation' | 'command_receipt'>;
// Optional observation fields retain compatibility with older Service responses.
export interface RunResponse extends Partial<ObservationFields> {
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
      // Full traces are diagnostic artifacts. Debug runs opt in separately;
      // normal runs keep the event stream without paying trace sampling/I/O cost.
      write_trace: false,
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

/** Read only one indexed history page; full results are fetched by run id. */
export async function getRunHistoryPage(
  options: { after?: string; limit?: number; lifecycle?: string } = {},
  signal?: AbortSignal,
): Promise<import('./generated').components['schemas']['OpsRunsPageResponse']> {
  const query = new URLSearchParams();
  if (options.after) query.set('after', options.after);
  if (options.limit !== undefined) query.set('limit', String(options.limit));
  if (options.lifecycle) query.set('lifecycle', options.lifecycle);
  const response = await apiFetch(`/api/ops/runs/page?${query}`, { signal });
  await ensureOk(response, 'run history page failed');
  return response.json();
}
