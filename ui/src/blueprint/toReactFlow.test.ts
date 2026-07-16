import { describe, expect, it } from 'vitest';

import { graphToReactFlow } from './toReactFlow';
import type { BlueprintNodeTemplate } from '../api/client';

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
        package_execution_kind: 'blueprint_program',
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
      packageExecutionKind: 'blueprint_program',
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

  it('renders Framework flow nodes and exec edges as a distinct control plane', () => {
    const flowTemplate: BlueprintNodeTemplate = {
      node_template_id: 'openocean.flow@1:Flow.Entry',
      manifest_node_id: 'Flow.Entry',
      display_name: '入口',
      plugin_display_name: 'OpenOcean Flow',
      plugin_id: 'openocean.flow',
      plugin_version: '1',
      category: 'flow',
      node_role: 'flow',
      activation_mode: 'exec_action',
      flow_node_kind: 'entry',
      adapter_source_schema_id: '', adapter_target_schema_id: '',
      adapter_lossless: false, adapter_deterministic: true,
      adapter_stateful: false, adapter_streaming: false,
      sockets: [{
        socket_id: 'out', node_template_id: 'openocean.flow@1:Flow.Entry', pin_id: 'out',
        field_path: '', direction: 'output', socket_kind: 'exec', schema_id: '', type_id: 'exec',
        value_type: 'exec', unit: '', shape: [], semantic_tags: [], required: false, widget: '',
        enum_values: [], default_value: '', connectable: true, group: '', importance: 'normal',
        display_name: '执行', description: '',
      }],
    };
    const converted = graphToReactFlow({
      id: 'asset.hybrid', execution_model: 'hybrid_token',
      nodes: [
        { id: 'entry', manifest_node_id: 'Flow.Entry', plugin_id: 'openocean.flow', plugin_version: '1', outputs: [{ id: 'out', kind: 'exec' }] },
        { id: 'return', manifest_node_id: 'Flow.Return', plugin_id: 'openocean.flow', plugin_version: '1', inputs: [{ id: 'in', kind: 'exec' }] },
      ],
      edges: [{ id: 'exec-edge', kind: 'exec', from_node_id: 'entry', from_pin_id: 'out', to_node_id: 'return', to_pin_id: 'in' }],
    }, { nodeTemplates: [flowTemplate] });

    expect(converted.nodes[0]?.type).toBe('flowNode');
    expect(converted.nodes[0]?.data).toMatchObject({ flowNodeKind: 'entry' });
    expect(converted.edges[0]?.className).toBe('exec-edge');
    expect(converted.edges[0]?.data).toMatchObject({ edgeKind: 'exec' });
  });

  it('shows APKG action exec sockets only in explicit hybrid mode', () => {
    const template = {
      node_template_id: 'vendor.action@1.0.0:Vendor.Action',
      manifest_node_id: 'Vendor.Action',
      display_name: 'Vendor Action',
      plugin_display_name: 'Vendor',
      plugin_id: 'vendor.action',
      plugin_version: '1.0.0',
      category: 'algorithm',
      node_role: 'algorithm',
      activation_mode: 'exec_action',
      sockets: [
        { socket_id: 'in', pin_id: 'in', field_path: '', direction: 'input', socket_kind: 'exec' },
        { socket_id: 'out', pin_id: 'out', field_path: '', direction: 'output', socket_kind: 'exec' },
      ],
    } as BlueprintNodeTemplate;
    const node = {
      id: 'action', manifest_node_id: 'Vendor.Action',
      plugin_id: 'vendor.action', plugin_version: '1.0.0',
    };

    const dataflow = graphToReactFlow(
      { id: 'dataflow', execution_model: 'dataflow', nodes: [node], edges: [] },
      { nodeTemplates: [template] },
    );
    const hybrid = graphToReactFlow(
      { id: 'hybrid', execution_model: 'hybrid_token', nodes: [node], edges: [] },
      { nodeTemplates: [template] },
    );

    expect(dataflow.nodes[0]?.data).toMatchObject({ execInputs: [], execOutputs: [] });
    expect(hybrid.nodes[0]?.data).toMatchObject({
      execInputs: [{ pin_id: 'in' }],
      execOutputs: [{ pin_id: 'out' }],
    });
  });
});
