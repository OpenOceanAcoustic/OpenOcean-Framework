import { apiFetch } from './runtime';
import type { components } from './generated';
import { ensureOk } from './http';

export type ContractEndpoint = components['schemas']['ContractEndpoint'];

export type ServiceContract = components['schemas']['ContractResponse'];

export async function fetchContract(signal?: AbortSignal): Promise<ServiceContract> {
  const response = await apiFetch('/api/contract', { signal });
  await ensureOk(response, 'contract request failed');
  return response.json() as Promise<ServiceContract>;
}
