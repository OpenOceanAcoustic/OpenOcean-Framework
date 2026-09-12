import { describe, expect, it } from 'vitest';

import { PRODUCT_VERSION } from './productVersion';

describe('product version', () => {
  it('is injected from the repository VERSION fact', () => {
    expect(PRODUCT_VERSION).toBe('0.0.1-alpha.1');
  });
});
