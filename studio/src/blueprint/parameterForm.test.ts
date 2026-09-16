import { describe, expect, it } from 'vitest';
import { parameterForms, validateParameterForm } from './parameterForm';
import type { PluginInspectResponse } from '../api/plugins';

function metadata(contracts: unknown[]): PluginInspectResponse {
  return { interfaces: [{ schema_id: 'test.Options', interface_json: { canonical_schema: {
    contract_package_closure: [JSON.stringify({ format: 'openocean.contract-package.v1', contracts })],
  } } }] } as PluginInspectResponse;
}
describe('exact contract form descriptions', () => {
  it('resolves referenced fields, units, enums and literal dotted field names', () => {
    const source = metadata([
      { id: 'test.Options', fields: [{ id: 'a.b', type: 'array', items: 'test.Point' }] },
      { id: 'test.Point', fields: [{ id: 'depth', type: 'float64', unit: 'm', min: 0 },
        { id: 'mode', type: 'string', enum: ['first', 'second'] }] },
    ]);
    const forms = parameterForms(source, 'test.Options')!;
    expect(forms['a.b'].items?.fields?.depth.unit).toBe('m');
    expect(() => validateParameterForm(forms['a.b'], [{ depth: -1, mode: 'first' }], 'points')).toThrow('depth');
    expect(() => validateParameterForm(forms['a.b'], [{ depth: 1, mode: 'unknown' }], 'points')).toThrow('mode');
    expect(() => validateParameterForm(forms['a.b'], [{ depth: 1, mode: 'first' }], 'points')).not.toThrow();
    expect(parameterForms(source, 'test.Options')).toBe(forms);
  });
  it('rejects unresolved and recursive references instead of rendering a guessed schema', () => {
    for (const ref of ['missing', 'test.Options']) {
      expect(() => parameterForms(metadata([{ id: 'test.Options', fields: [{ id: 'x', type: 'ref', ref }] }]), 'test.Options')).toThrow();
    }
  });
  it('does not share different installed versions by schema name', () => {
    const first = metadata([{ id: 'test.Options', fields: [{ id: 'x', type: 'float64' }] }]);
    const second = metadata([{ id: 'test.Options', fields: [{ id: 'x', type: 'string' }] }]);
    expect(parameterForms(first, 'test.Options')?.x.type).toBe('float64');
    expect(parameterForms(second, 'test.Options')?.x.type).toBe('string');
  });
});
