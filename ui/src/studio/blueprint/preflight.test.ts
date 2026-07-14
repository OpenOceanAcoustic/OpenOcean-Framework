import type { Edge, Node } from '@xyflow/react';
import { describe, expect, it } from 'vitest';

import type { PluginNodeData } from '../../components/PluginNode';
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
});
