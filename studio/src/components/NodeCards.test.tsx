import { cleanup, render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { ReactFlowProvider, type NodeProps } from '@xyflow/react';
import { afterEach, describe, expect, it, vi } from 'vitest';

import { PluginNode, type PluginNodeData } from './PluginNode';
import { FlowNode, type FlowNodeData } from './FlowNode';
import { SinkNode, type SinkNodeData } from './SinkNode';
import { ValueControlNode, type ValueControlNodeData } from './ValueControlNode';

afterEach(cleanup);

describe('blueprint node cards', () => {
  it('exposes a close action that requests semantic node deletion', async () => {
    const user = userEvent.setup();
    const onDelete = vi.fn();
    renderNode(PluginNode, {
      label: 'OOB 计算', nodeId: 'compute', inputs: [], outputs: [], onDelete,
    } satisfies PluginNodeData);

    await user.click(screen.getByRole('button', { name: '删除节点 OOB 计算' }));
    expect(onDelete).toHaveBeenCalledWith('compute');
  });

  it('renders the same close action for control and sink cards', () => {
    renderNode(ValueControlNode, {
      label: '频率', nodeId: 'frequency', manifestNodeId: 'Builtin.Value.Number',
      valueKind: 'number', value: 50, onDelete: vi.fn(),
    } satisfies ValueControlNodeData);
    expect(screen.getByRole('button', { name: '删除节点 频率' })).toBeEnabled();
    cleanup();

    renderNode(SinkNode, {
      label: 'SHD 写入器', nodeId: 'writer', manifestNodeId: 'OOB.ShdWriter',
      sinkKind: 'save-artifact', inputPinId: 'artifact', onDelete: vi.fn(), deleteDisabled: true,
    } satisfies SinkNodeData);
    expect(screen.getByRole('button', { name: '删除节点 SHD 写入器' })).toBeDisabled();
  });

  it('does not visually select the first enum value before it is persisted', async () => {
    const user = userEvent.setup();
    const onFieldValueChange = vi.fn();
    renderNode(PluginNode, {
      label: 'OOB SHD Writer', nodeId: 'writer', payload: {},
      inputs: [{
        id: 'input', label: 'Input', schemaId: 'oob.shd_writer.request.v2',
        fields: [{
          id: 'plot_type', label: 'plot_type', type: 'string', required: true,
          defaultValue: '', group: 'SHD Header', visibility: 'primary',
          widget: 'select', connectable: true,
          enumValues: ['rectilinear', 'irregular'],
        }],
      }],
      outputs: [], onFieldValueChange,
    } satisfies PluginNodeData);

    const select = screen.getByRole('combobox');
    expect(select).toHaveValue('');
    expect(screen.getByRole('option', { name: '请选择…' })).toBeDisabled();

    await user.selectOptions(select, 'rectilinear');
    expect(onFieldValueChange).toHaveBeenCalledWith(
      'writer', 'input', expect.objectContaining({ id: 'plot_type' }), 'rectilinear',
    );
  });

  it('renders nested ADL groups while keeping sockets on leaf fields only', () => {
    const { container } = renderNode(PluginNode, {
      label: 'OOB', nodeId: 'oob', payload: {},
      inputs: [{
        id: 'input', label: 'Input', schemaId: 'oob.request.v1',
        groups: [
          { path: 'environment', label: '环境', importance: 'primary', expansion: 'expanded' },
          { path: 'environment.advanced', label: '高级环境', parentPath: 'environment', importance: 'advanced', expansion: 'collapsed' },
        ],
        fields: [
          { id: 'environment.model', parentPath: 'environment', label: '模型', type: 'string', required: true, group: '', visibility: 'normal', widget: 'text', connectable: true },
          { id: 'environment.advanced.seed', parentPath: 'environment.advanced', label: '种子', type: 'int64', required: false, group: '', visibility: 'advanced', widget: 'number', connectable: true },
          { id: 'environment.secret', parentPath: 'environment', label: '内部字段', type: 'string', required: false, group: '', visibility: 'hidden', widget: 'text', connectable: true },
        ],
      }], outputs: [],
    } satisfies PluginNodeData);

    expect(screen.getByText('环境')).toBeVisible();
    expect(screen.getByText('模型')).toBeVisible();
    expect(screen.queryByText('内部字段')).toBeNull();
    expect(container.querySelector('[data-handleid="input::environment"]')).toBeNull();
    expect(container.querySelector('[data-handleid="input::environment.model"]')).not.toBeNull();
    const advanced = screen.getByText('高级环境').closest('details');
    expect(advanced).not.toHaveAttribute('open');
  });

  it('keeps process exec inputs and outputs in one visible control bar', () => {
    const { container } = renderNode(PluginNode, {
      label: 'OOB', nodeId: 'oob', inputs: [], outputs: [],
      execInputs: [blueprintSocket('in', 'input', 'In')],
      execOutputs: [
        blueprintSocket('out', 'output', 'Out'),
        blueprintSocket('failed', 'output', 'Failed'),
      ],
    } satisfies PluginNodeData);

    const controlBar = container.querySelector('.plugin-exec-control-bar');
    expect(controlBar).not.toBeNull();
    expect(controlBar?.querySelector('[data-handleid="in"]')).not.toBeNull();
    expect(controlBar?.querySelector('[data-handleid="out"]')).not.toBeNull();
    expect(controlBar?.querySelector('[data-handleid="failed"]')).not.toBeNull();
  });

  it('shows the Graph Failed default route until failure is explicitly connected', () => {
    const failure = {
      ...blueprintSocket('failed', 'output', 'Failed'),
      outcome_id: 'failed',
      outcome_class: 'failure',
      terminal_allowed: false,
      default_route: 'graph_failed',
    };
    const { rerender } = renderNode(PluginNode, {
      label: 'OOB', nodeId: 'oob', inputs: [], outputs: [],
      execInputs: [blueprintSocket('in', 'input', 'In')],
      execOutputs: [failure],
      connectedHandles: [],
    } satisfies PluginNodeData);
    expect(screen.getByText('默认失败路由 → 图失败')).toBeVisible();

    const connected = {
      label: 'OOB', nodeId: 'oob', inputs: [], outputs: [],
      execInputs: [blueprintSocket('in', 'input', 'In')],
      execOutputs: [failure],
      connectedHandles: ['failed'],
    } satisfies PluginNodeData;
    rerender(<ReactFlowProvider><PluginNode {...({
      id: connected.nodeId, data: connected, selected: false,
    } as unknown as NodeProps)} /></ReactFlowProvider>);
    expect(screen.getByText('失败 → 已连接')).toBeVisible();
  });

  it('edits an unconnected Branch condition from the flow card', async () => {
    const user = userEvent.setup();
    const onFieldValueChange = vi.fn();
    renderNode(FlowNode, {
      label: '分支', nodeId: 'branch', flowNodeKind: 'if', payload: { value: false },
      connectedHandles: [], onFieldValueChange,
      sockets: [
        flowSocket('in', 'exec', 'input', 'In'),
        flowSocket('condition', 'value', 'input', 'Condition', 'bool', 'checkbox'),
        flowSocket('then', 'exec', 'output', 'Then'),
        flowSocket('else', 'exec', 'output', 'Else'),
      ],
    } satisfies FlowNodeData);

    const condition = screen.getByRole('checkbox', { name: 'Condition' });
    expect(condition).not.toBeChecked();
    await user.click(condition);
    expect(onFieldValueChange).toHaveBeenCalledWith(
      'branch', 'condition', expect.objectContaining({ id: 'value', type: 'bool' }), true,
    );
  });

  it('refreshes an existing flow field editor when the document payload changes', () => {
    const sockets = [
      flowSocket('in', 'exec', 'input', 'In'),
      flowSocket('limit', 'value', 'input', 'Limit', 'int64', 'number'),
      flowSocket('out', 'exec', 'output', 'Out'),
    ];
    const first = {
      label: 'Loop', nodeId: 'loop', flowNodeKind: 'while', payload: { value: 4 },
      connectedHandles: [], sockets,
    } satisfies FlowNodeData;
    const rendered = renderNode(FlowNode, first);
    expect(screen.getByRole('spinbutton', { name: 'Limit' })).toHaveValue(4);

    const refreshed = { ...first, payload: { value: 9 } } satisfies FlowNodeData;
    rendered.rerender(
      <ReactFlowProvider>
        <FlowNode {...({ id: refreshed.nodeId, data: refreshed, selected: false } as unknown as NodeProps)} />
      </ReactFlowProvider>,
    );

    expect(screen.getByRole('spinbutton', { name: 'Limit' })).toHaveValue(9);
  });
});

function renderNode(
  Component: (props: NodeProps) => React.ReactNode,
  data: PluginNodeData | FlowNodeData | SinkNodeData | ValueControlNodeData,
) {
  return render(
    <ReactFlowProvider>
      <Component {...({ id: data.nodeId, data, selected: false } as unknown as NodeProps)} />
    </ReactFlowProvider>,
  );
}

function flowSocket(
  pinId: string,
  fieldPath: string,
  direction: 'input' | 'output',
  displayName: string,
  valueType = 'exec',
  widget = 'none',
): FlowNodeData['sockets'][number] {
  return {
    socket_id: `${pinId}::${fieldPath}`,
    node_template_id: 'openocean.flow@1:Flow.Branch',
    pin_id: pinId,
    field_path: fieldPath,
    direction,
    socket_kind: valueType === 'exec' ? 'exec' : 'data',
    schema_id: valueType === 'exec' ? '' : 'openocean.flow.bool.v1',
    type_id: valueType,
    value_type: valueType,
    unit: '', shape: [], semantic_tags: [], required: direction === 'input',
    widget, enum_values: [], default_value: '', connectable: true,
    group: 'Flow', importance: 'primary', display_name: displayName, description: '',
  };
}

function blueprintSocket(
  pinId: string,
  direction: 'input' | 'output',
  displayName: string,
): NonNullable<PluginNodeData['execInputs']>[number] {
  return {
    socket_id: pinId,
    node_template_id: 'openocean.test@1:OOB',
    pin_id: pinId,
    field_path: '',
    direction,
    socket_kind: 'exec',
    schema_id: '',
    type_id: 'exec',
    value_type: 'exec',
    unit: '', shape: [], semantic_tags: [], required: direction === 'input',
    widget: '', enum_values: [], default_value: '', connectable: true,
    group: 'Execution', importance: 'primary', display_name: displayName, description: '',
    outcome_id: '', outcome_class: '', terminal_allowed: false, default_route: '',
  };
}
