import { setProductVersion, STUDIO_VERSION } from '../productVersion';


export interface StudioRuntimeConfig {
  format: 'openocean.studio.runtime_config.v1' | string;
  api_base: string;
  product_version: string;
  framework_version: string;
  service_version: string;
  studio_version: string;
}

const DEFAULT_CONFIG: StudioRuntimeConfig = {
  format: 'openocean.studio.runtime_config.v1',
  api_base: '/api',
  product_version: STUDIO_VERSION,
  framework_version: 'unknown',
  service_version: 'unknown',
  studio_version: STUDIO_VERSION,
};

let currentConfig = { ...DEFAULT_CONFIG };

function normalizedApiBase(value: string): string {
  const trimmed = value.trim().replace(/\/$/, '');
  if (trimmed.startsWith('/')) return trimmed;
  const url = new URL(trimmed);
  if (!['http:', 'https:'].includes(url.protocol)) {
    throw new Error('Studio API base must use HTTP(S) or a same-origin path');
  }
  if (!['127.0.0.1', 'localhost', '::1'].includes(url.hostname)) {
    throw new Error('Studio v1 only permits a loopback API host');
  }
  return url.toString().replace(/\/$/, '');
}

export function applyStudioRuntimeConfig(config: StudioRuntimeConfig): void {
  if (config.format !== 'openocean.studio.runtime_config.v1') {
    throw new Error(`unsupported Studio runtime config format: ${config.format}`);
  }
  currentConfig = {
    ...config,
    api_base: normalizedApiBase(config.api_base),
  };
  setProductVersion(config.product_version);
}

export function resetStudioRuntimeConfig(): void {
  currentConfig = { ...DEFAULT_CONFIG };
  setProductVersion(DEFAULT_CONFIG.product_version);
}

export function studioRuntimeConfig(): StudioRuntimeConfig {
  return { ...currentConfig };
}

export function resolveApiUrl(path: string): string {
  if (!path.startsWith('/api')) return path;
  return `${currentConfig.api_base}${path.slice(4)}`;
}

export function apiFetch(path: string, init?: RequestInit): Promise<Response> {
  return fetch(resolveApiUrl(path), init);
}

export async function loadStudioRuntimeConfig(
  path = '/openocean-studio-config.json',
): Promise<StudioRuntimeConfig> {
  const response = await fetch(path, { cache: 'no-store' });
  if (!response.ok) {
    if (response.status === 404) return studioRuntimeConfig();
    throw new Error(`Studio runtime config request failed: HTTP ${response.status}`);
  }
  const config = await response.json() as StudioRuntimeConfig;
  applyStudioRuntimeConfig(config);
  return studioRuntimeConfig();
}
