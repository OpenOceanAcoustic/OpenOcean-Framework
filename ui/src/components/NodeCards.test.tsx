import { cleanup, render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { ReactFlowProvider, type NodeProps } from '@xyflow/react';
import { afterEach, describe, expect, it, vi } from 'vitest';

import { PluginNode, type PluginNodeData } from './PluginNode';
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
});

function renderNode(
  Component: (props: NodeProps) => React.ReactNode,
  data: PluginNodeData | SinkNodeData | ValueControlNodeData,
) {
  render(
    <ReactFlowProvider>
      <Component {...({ id: data.nodeId, data, selected: false } as unknown as NodeProps)} />
    </ReactFlowProvider>,
  );
}
