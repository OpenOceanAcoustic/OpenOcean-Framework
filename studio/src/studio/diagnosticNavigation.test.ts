import { describe, expect, it } from 'vitest';
import { diagnosticProblems, frameSourceLocation } from './diagnosticNavigation';

describe('diagnostic source navigation', () => {
  it('preserves supplied nested context and actionable suggestions without guessing absent fields', () => {
    const problems = diagnosticProblems({ diagnostics: [{ code: 'unavailable', severity: 'error', message: 'missing input',
      asset_id: 'inner', node_id: 'compute', pin_id: 'input', field_path: 'value', call_site_path: 'root/a/b', suggestion: 'bind input' },
      null, { message: 123 }] }, '编译器');
    expect(problems).toHaveLength(1);
    expect(problems[0]).toMatchObject({ assetId: 'inner', nodeId: 'compute', pinId: 'input', fieldPath: 'value', callSite: 'root/a/b', suggestion: 'bind input' });
    expect(diagnosticProblems({ diagnostics: [{ message: 'bad' }] }, '编译器')[0].assetId).toBeUndefined();
  });
  it('strips only the exact runtime frame prefix from source nodes', () => {
    expect(frameSourceLocation({ id: 'root/a#2', assetId: 'inner', callableName: 'inner', nodeId: 'root/a#2::compute', callSite: 'root/a' }))
      .toEqual({ assetId: 'inner', nodeId: 'compute', callSite: 'root/a' });
    expect(frameSourceLocation({ id: 'root/a#2', assetId: 'inner', callableName: 'inner', nodeId: 'other::compute' }).nodeId).toBe('other::compute');
  });
});
