import type { Edge, Node } from '@xyflow/react';
import { describe, expect, it } from 'vitest';

import type { PluginNodeData } from '../../components/PluginNode';
import type { FlowNodeData } from '../../components/FlowNode';
import { preflightBlueprint } from './preflight';

function pluginNode(payload: Record<string, unknown> = {}): Node {
  const data: PluginNodeData = {
    label: 'Metadata Plugin',
    nodeId: 'plugin',
    payload,
    inputs: [{
      id: 'input',
      label: 'Input',
      schemaId: 'demo.request.v1',
      fields: [
        {
          id: 'run_type', label: 'Run type', type: 'string', required: true,
          group: 'General', visibility: 'primary', widget: 'select', connectable: true,
          enumValues: ['coherent', 'incoherent'],
        },
        {
          id: 'frequency', label: 'Frequency', type: 'float64', required: true,
          defaultValue: '50', group: 'General', visibility: 'primary',
          widget: 'number', connectable: true,
        },
      ],
    }],
    outputs: [{
      id: 'output', label: 'Output', schemaId: 'demo.result.v1',
      fields: [{
        id: 'artifact', label: 'Artifact', type: 'artifact_ref', required: true,
        group: 'General', visibility: 'primary', widget: 'json', connectable: true,
      }],
    }],
  };
  return { id: 'plugin', type: 'pluginNode', position: { x: 0, y: 0 }, data: data as unknown as Record<string, unknown> };
}

describe('blueprint preflight', () => {
  it('rejects missing required metadata fields before contacting the runner', () => {
    const problems = preflightBlueprint([pluginNode()], []);
    expect(problems).toEqual([expect.objectContaining({
      code: 'required_input_missing', nodeId: 'plugin', pinId: 'input', fieldPath: 'run_type',
    })]);
  });

  it('accepts persisted values, schema defaults, or an upstream connection', () => {
    expect(preflightBlueprint([pluginNode({ run_type: 'coherent' })], [])).toEqual([]);
    const connected: Edge = {
      id: 'edge', source: 'source', target: 'plugin',
      sourceHandle: 'output::value', targetHandle: 'input::run_type',
    };
    const source: Node = {
      id: 'source', type: 'pluginNode', position: { x: 0, y: 0 },
      data: {
        label: 'Source', nodeId: 'source', inputs: [],
        outputs: [{
          id: 'output', label: 'Output', schemaId: 'demo.value.v1',
          fields: [{
            id: 'value', label: 'Value', type: 'string', required: true,
            group: 'General', visibility: 'primary', widget: 'text', connectable: true,
          }],
        }],
      } as unknown as Record<string, unknown>,
    };
    expect(preflightBlueprint([source, pluginNode()], [connected])).toEqual([]);
  });

  it('rejects invalid enum values and duplicate target connections', () => {
    expect(preflightBlueprint([pluginNode({ run_type: 'invalid' })], [])
      .map((item) => item.code)).toContain('invalid_enum_value');
    const edges: Edge[] = [
      { id: 'a', source: 'a', target: 'plugin', sourceHandle: 'output::artifact', targetHandle: 'input::run_type' },
      { id: 'b', source: 'b', target: 'plugin', sourceHandle: 'output::artifact', targetHandle: 'input::run_type' },
    ];
    const problems = preflightBlueprint([pluginNode({ run_type: 'invalid' })], edges);
    expect(problems.map((item) => item.code)).toEqual(expect.arrayContaining([
      'duplicate_target_connection', 'unknown_source_node',
    ]));
  });

  it('recognizes flow exec sockets and validates fixed Branch inputs', () => {
    const entry = flowNode('entry', 'entry', [flowSocket('out', 'output', 'exec')], {});
    const branch = flowNode('branch', 'if', [
      flowSocket('in', 'input', 'exec'),
      flowSocket('condition', 'input', 'bool', 'value', true),
      flowSocket('then', 'output', 'exec'),
      flowSocket('else', 'output', 'exec'),
    ], { value: false });
    const thenReturn = flowNode('then-return', 'return', [flowSocket('in', 'input', 'exec')], {});
    const elseReturn = flowNode('else-return', 'return', [flowSocket('in', 'input', 'exec')], {});
    const edges: Edge[] = [
      { id: 'entry-branch', source: 'entry', sourceHandle: 'out', target: 'branch', targetHandle: 'in' },
      { id: 'then', source: 'branch', sourceHandle: 'then', target: 'then-return', targetHandle: 'in' },
      { id: 'else', source: 'branch', sourceHandle: 'else', target: 'else-return', targetHandle: 'in' },
    ];
    expect(preflightBlueprint([entry, branch, thenReturn, elseReturn], edges)).toEqual([]);

    const missing = flowNode('branch', 'if', [
      flowSocket('condition', 'input', 'bool', 'value', true),
    ], {});
    expect(preflightBlueprint([missing], [])).toEqual([
      expect.objectContaining({ code: 'required_input_missing', nodeId: 'branch', pinId: 'condition', fieldPath: 'value' }),
    ]);
  });
});

function flowNode(
  id: string,
  flowNodeKind: string,
  sockets: FlowNodeData['sockets'],
  payload: Record<string, unknown>,
): Node {
  const data: FlowNodeData = { label: id, nodeId: id, flowNodeKind, sockets, payload };
  return { id, type: 'flowNode', position: { x: 0, y: 0 }, data: data as unknown as Record<string, unknown> };
}

function flowSocket(
  pinId: string,
  direction: 'input' | 'output',
  valueType: string,
  fieldPath = 'exec',
  required = direction === 'input',
): FlowNodeData['sockets'][number] {
  return {
    socket_id: `${pinId}::${fieldPath}`, node_template_id: 'flow', pin_id: pinId,
    field_path: fieldPath, direction, socket_kind: valueType === 'exec' ? 'exec' : 'data',
    schema_id: valueType === 'exec' ? '' : `openocean.flow.${valueType}.v1`,
    type_id: valueType, value_type: valueType, unit: '', shape: [], semantic_tags: [],
    required, widget: valueType === 'bool' ? 'checkbox' : 'none', enum_values: [],
    default_value: '', connectable: true, group: 'Flow', importance: 'primary',
    display_name: pinId, description: '',
  };
}
