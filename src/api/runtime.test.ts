import { afterEach, describe, expect, it } from 'vitest';

import {
  applyStudioRuntimeConfig,
  resetStudioRuntimeConfig,
  resolveApiUrl,
  studioRuntimeConfig,
} from './runtime';


describe('Studio runtime distribution config', () => {
  afterEach(() => resetStudioRuntimeConfig());

  it('uses same-origin /api by default', () => {
    expect(resolveApiUrl('/api/contract')).toBe('/api/contract');
    expect(studioRuntimeConfig().studio_version).toBe('0.0.1-alpha.1');
  });

  it('allows Distribution to inject an API base and product identity', () => {
    applyStudioRuntimeConfig({
      format: 'openocean.studio.runtime_config.v1',
      api_base: 'http://127.0.0.1:9876/api/',
      product_version: '0.0.1-alpha.1',
      framework_version: '0.0.1-alpha.1',
      service_version: '0.0.1-alpha.1',
      studio_version: '0.0.1-alpha.1',
    });

    expect(resolveApiUrl('/api/runs/demo')).toBe('http://127.0.0.1:9876/api/runs/demo');
    expect(studioRuntimeConfig().product_version).toBe('0.0.1-alpha.1');
  });

  it('rejects an unsupported runtime config format', () => {
    expect(() => applyStudioRuntimeConfig({
      format: 'other.config',
      api_base: '/api',
      product_version: 'x',
      framework_version: 'x',
      service_version: 'x',
      studio_version: 'x',
    })).toThrow(/runtime config format/i);
  });
});
