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
} from '../blueprint/schemaInterpreter';

const assert = {
  equal(actual: unknown, expected: unknown) {
    if (actual !== expected) {
      throw new Error(`expected ${String(expected)}, got ${String(actual)}`);
    }
  },
  deepEqual(actual: unknown, expected: unknown) {
    const actualText = JSON.stringify(actual);
    const expectedText = JSON.stringify(expected);
    if (actualText !== expectedText) {
      throw new Error(`expected ${expectedText}, got ${actualText}`);
    }
  },
};

const metadata: PluginInspectResponse = {
  ok: true,
  plugin_id: 'openocean.test',
  plugin_version: '1.0.0',
  install_root: '/tmp/plugin',
  package_json: {},
  manifest_json: {},
  sample_payload_json: {},
  interfaces: [
    {
      schema_id: 'openocean.test.request.v1',
      schema_version: '1',
      interface_hash: 'xxh256:test',
      path: 'interfaces/request.json',
      interface_json: {
        canonical_schema: {
          fields: [
            {
              id: 'canonical_only',
              type: 'string',
              default_value: '"ignored"',
            },
          ],
        },
      },
      editor_payload: {
        fields: [
          {
            id: 'editor_only',
            type: 'float64',
            default_value: '12.5',
          },
        ],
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
    },
  ],
};

const fields = fieldsForSchema(metadata, 'openocean.test.request.v1');
assert.equal(fields.length, 3);
assert.equal(fields[0].id, 'bellhop_payload.freq');
assert.equal(fields[0].importance, 'critical');
assert.equal(fields[0].widget, 'number');
assert.equal(fields[1].id, 'bellhop_payload.RunType');
assert.deepEqual(fields[1].enumValues, ['Ray', 'CoherentTL']);
assert.equal(fields[2].visibility, 'hidden');

const pluginNode: PluginNodeData = {
  label: 'Test',
  nodeId: 'node',
  inputs: [{ id: 'input', label: 'Input', schemaId: 'openocean.test.request.v1', fields }],
  outputs: [],
};
assert.deepEqual(defaultPayloadForNode(pluginNode), {
  bellhop_payload: {
    freq: 50,
    RunType: 'Ray',
  },
  hidden_field: true,
});

assert.equal(controlKindForField(fields[0]), 'number');
assert.equal(controlKindForField(fields[1]), 'enum');
assert.equal(sinkKindForField({ ...fields[1], id: 'artifacts', type: 'artifact_descriptor' }, 'save'), 'save_artifact');
assert.equal(sinkKindForField(fields[0], 'plot'), 'plot_preview');
assert.equal(parseDefaultValue(fields[0]), 50);
assert.equal(normalizeFieldInput(fields[0], '75.5'), 75.5);
assert.deepEqual(normalizeFieldInput({ ...fields[0], widget: 'json', type: 'json' }, '{"ok":true}'), { ok: true });

const payload: Record<string, unknown> = {};
setPathValue(payload, 'bellhop_payload.freq', 100);
assert.equal(getPathValue(payload, 'bellhop_payload.freq'), 100);
assert.deepEqual(parseFieldHandle('input::bellhop_payload.freq'), {
  pin: 'input',
  field: 'bellhop_payload.freq',
});
assert.deepEqual(parseFieldHandle('input'), { pin: 'input', field: '' });
assert.equal(parseFieldHandle(''), null);
assert.equal(parseFieldHandle('::field'), null);
assert.equal(sanitizeId('bellhop_payload.freq'), 'bellhop_payload_freq');

const drafts = payloadDraftsForNodes(
  [
    { id: 'plugin', type: 'pluginNode', data: pluginNode },
    { id: 'control', type: 'valueControlNode', data: { value: 7 } },
    { id: 'sink', type: 'sinkNode', data: { path: 'out.json' } },
  ],
  { sample: true },
);
assert.deepEqual(drafts.plugin, { sample: true });
assert.deepEqual(drafts.control, { value: 7 });
assert.deepEqual(drafts.sink, { path: 'out.json' });
