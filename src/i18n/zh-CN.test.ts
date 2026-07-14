import { describe, expect, it } from 'vitest';

import { fieldLabel, runtimeStateLabel, uiText } from './zh-CN';

describe('Chinese Studio locale', () => {
  it('translates product controls while preserving unknown contract identifiers', () => {
    expect(uiText('validate')).toBe('校验');
    expect(runtimeStateLabel('cache-hit')).toBe('缓存命中');
    expect(fieldLabel('receiver_ranges')).toBe('接收距离');
    expect(fieldLabel('vendor.private_field')).toBe('vendor.private_field');
  });
});
