import { describe, expect, it } from 'vitest';

import type { PluginInspectResponse } from '../api/client';
import type { PluginNodeData } from '../components/PluginNode';
import {
  controlKindForField,
  defaultPayloadForNode,
  fieldsForSchema,
  getPathValue,
  normalizeFieldInput,
  parseDefaultValue,
  parseFieldHandle,
  payloadDraftsForNodes,
  sanitizeId,
  setPathValue,
  sinkKindForField,
} from './schemaInterpreter';

const metadata: PluginInspectResponse = {
  ok: true,
  plugin_id: 'openocean.test',
  plugin_version: '1.0.0',
  install_root: '/tmp/plugin',
  package_json: {},
  manifest_json: {},
  sample_payload_json: {},
  interfaces: [{
    schema_id: 'openocean.test.request.v1',
    schema_version: '1',
    interface_hash: 'xxh256:test',
    path: 'interfaces/request.json',
    interface_json: {
      canonical_schema: {
        fields: [{ id: 'canonical_only', type: 'string', default_value: '"ignored"' }],
      },
    },
    editor_payload: {
      fields: [{ id: 'editor_only', type: 'float64', default_value: '12.5' }],
    },
    editor_yaml: `
fields:
  - id: bellhop_payload.RunType
    display_name: Run type
    display_order: 2
    type: string
    required: true
    default_value: '"Ray"'
    enum_values: [Ray, CoherentTL]
    editor:
      group: Source
      visibility: primary
      widget: select
  - id: bellhop_payload.freq
    display_name: Frequency
    display_order: 1
    type: float64
    required: true
    default_value: "50.0"
    unit: Hz
    editor:
      group: Source
      importance: critical
      widget: number
  - id: hidden_field
    display_order: 3
    type: bool
    default_value: "true"
    editor:
      visibility: hidden
`,
  }],
};

function interpretedNode(): PluginNodeData {
  const fields = fieldsForSchema(metadata, 'openocean.test.request.v1');
  return {
    label: 'Test',
    nodeId: 'node',
    inputs: [{ id: 'input', label: 'Input', schemaId: 'openocean.test.request.v1', fields }],
    outputs: [],
  };
}

describe('schema metadata interpretation', () => {
  it('prefers editor YAML and preserves structured field identities', () => {
    const fields = fieldsForSchema(metadata, 'openocean.test.request.v1');

    expect(fields).toHaveLength(3);
    expect(fields[0]).toMatchObject({
      id: 'bellhop_payload.freq',
      importance: 'critical',
      widget: 'number',
    });
    expect(fields[1].id).toBe('bellhop_payload.RunType');
    expect(fields[1].enumValues).toEqual(['Ray', 'CoherentTL']);
    expect(fields[2].visibility).toBe('hidden');
    expect(defaultPayloadForNode(interpretedNode())).toEqual({
      bellhop_payload: { freq: 50, RunType: 'Ray' },
      hidden_field: true,
    });
  });

  it('normalizes controls, sinks, values, and structured paths', () => {
    const fields = fieldsForSchema(metadata, 'openocean.test.request.v1');
    expect(controlKindForField(fields[0])).toBe('number');
    expect(controlKindForField(fields[1])).toBe('enum');
    expect(sinkKindForField(
      { ...fields[1], id: 'artifacts', type: 'artifact_descriptor' },
      'save',
    )).toBe('save_artifact');
    expect(sinkKindForField(fields[0], 'plot')).toBe('plot_preview');
    expect(parseDefaultValue(fields[0])).toBe(50);
    expect(normalizeFieldInput(fields[0], '75.5')).toBe(75.5);
    expect(normalizeFieldInput(
      { ...fields[0], widget: 'json', type: 'json' },
      '{"ok":true}',
    )).toEqual({ ok: true });

    const payload: Record<string, unknown> = {};
    setPathValue(payload, ['bellhop_payload', 'freq'], 100);
    expect(getPathValue(payload, ['bellhop_payload', 'freq'])).toBe(100);
    expect(parseFieldHandle('input::bellhop_payload.freq')).toBeNull();
    expect(parseFieldHandle('input')).toBeNull();
    expect(parseFieldHandle('')).toBeNull();
    expect(parseFieldHandle('::field')).toBeNull();
    expect(sanitizeId('bellhop_payload.freq')).toBe('bellhop_payload_freq');
  });

  it('builds drafts for plugin, control, and sink nodes', () => {
    expect(payloadDraftsForNodes([
      { id: 'plugin', type: 'pluginNode', data: interpretedNode() },
      { id: 'control', type: 'valueControlNode', data: { value: 7 } },
      { id: 'sink', type: 'sinkNode', data: { path: 'out.json' } },
    ], { sample: true })).toEqual({
      plugin: { sample: true },
      control: { value: 7 },
      sink: { path: 'out.json' },
    });
  });
});

describe('payloadDraftsForNodes', () => {
  it('keeps an empty Blueprint placeholder free of plugin payload state', () => {
    const drafts = payloadDraftsForNodes([{
      id: 'asset.empty',
      data: { label: 'Empty Graph' },
    }]);

    expect(drafts).toEqual({ 'asset.empty': {} });
  });

  it('prefers persisted BlueprintDocument payloads over regenerated schema defaults', () => {
    const node = {
      id: 'plugin',
      type: 'pluginNode',
      data: {
        label: 'SHD Writer',
        nodeId: 'plugin',
        inputs: [{
          id: 'input',
          label: 'Input',
          schemaId: 'oob.shd_writer.request.v2',
          fields: [{
            id: 'attenuation',
            label: 'Attenuation',
            type: 'float64',
            required: true,
            group: 'SHD Header',
            visibility: 'primary',
            widget: 'number',
            connectable: true,
          }],
        }],
        outputs: [],
      },
    };
    const drafts = payloadDraftsForNodes(
      [node],
      {},
      { plugin: { attenuation: 0 } },
    );

    expect(drafts.plugin).toEqual({ attenuation: 0 });
  });
});
