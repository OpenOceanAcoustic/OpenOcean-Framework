import { describe, expect, it } from 'vitest';

import { graphToReactFlow } from './toReactFlow';

describe('graphToReactFlow', () => {
  it('represents an empty Blueprint as an empty canvas', () => {
    const converted = graphToReactFlow({ id: 'asset.empty', nodes: [], edges: [] });

    expect(converted).toEqual({ nodes: [], edges: [] });
  });

  it('uses APKG template names while preserving an optional instance alias', () => {
    const converted = graphToReactFlow({
      id: 'asset.apkg-name',
      nodes: [{
        id: 'compute-1',
        manifest_node_id: 'OOB.Run',
        plugin_id: 'openocean.demo.oob',
        plugin_version: '1.3.0',
        display_name: 'stale copied graph name',
        metadata: { ui: { instance_alias: '50Hz 声场计算' } },
      }],
      edges: [],
    }, {
      nodeTemplates: [{
        node_template_id: 'openocean.demo.oob@1.3.0:OOB.Run',
        manifest_node_id: 'OOB.Run',
        display_name: 'OOB 计算',
        plugin_display_name: 'OpenOcean OOB',
        plugin_id: 'openocean.demo.oob',
        plugin_version: '1.3.0',
        category: 'algorithm',
        node_role: 'algorithm',
        adapter_source_schema_id: '', adapter_target_schema_id: '',
        adapter_lossless: false, adapter_deterministic: true,
        adapter_stateful: false, adapter_streaming: false,
        sockets: [],
      }],
    });

    expect(converted.nodes[0]?.data).toMatchObject({
      label: '50Hz 声场计算',
      typeLabel: 'OOB 计算',
      pluginDisplayName: 'OpenOcean OOB',
      instanceAlias: '50Hz 声场计算',
    });
  });

  it('expands every backend field binding into an auditable socket edge', () => {
    const converted = graphToReactFlow({
      id: 'asset.multi-binding',
      nodes: [
        { id: 'compute', outputs: [{ id: 'output' }] },
        { id: 'writer', inputs: [{ id: 'input' }] },
      ],
      edges: [{
        id: 'backend-edge',
        from_node_id: 'compute',
        from_pin_id: 'output',
        to_node_id: 'writer',
        to_pin_id: 'input',
        field_bindings: [
          { source: { field_path: 'frequency_values' }, target_field: 'frequency_values' },
          { source: { field_path: 'theta_values' }, target_field: 'theta_values' },
        ],
      }],
    });

    expect(converted.edges).toHaveLength(2);
    expect(converted.edges.map((edge) => edge.targetHandle)).toEqual([
      'input::frequency_values',
      'input::theta_values',
    ]);
    expect(converted.edges.map((edge) => edge.data?.backendEdgeId)).toEqual([
      'backend-edge',
      'backend-edge',
    ]);
    expect(new Set(converted.edges.map((edge) => edge.id)).size).toBe(2);
  });
});
