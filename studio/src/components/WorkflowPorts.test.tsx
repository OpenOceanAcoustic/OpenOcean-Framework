import { fireEvent, render, screen } from '@testing-library/react';
import { ReactFlowProvider, type NodeProps } from '@xyflow/react';
import { describe, expect, it } from 'vitest';
import { PluginNode, type PluginNodeData } from './PluginNode';

describe('compact workflow cards', () => {
  it('keeps every object port available while contract fields and parameters are collapsed', () => {
    const fields = [{ id: 'depth', label: 'Depth', type: 'float64', required: true,
      group: 'General', visibility: 'normal', widget: 'number', connectable: false }];
    const data: PluginNodeData = { nodeId: 'model', label: 'Model',
      inputs: ['environment', 'source', 'receivers'].map(id => ({ id, label: id, schemaId: `test.${id}`,
        wholeObject: true, handleId: id, fields })),
      outputs: [{ id: 'result', label: 'result', schemaId: 'test.result', wholeObject: true, handleId: 'result', fields }],
      parameters: [{ id: 'options', label: 'Options', schemaId: 'test.options', fields }], payload: { depth: 5 } };
    const view = render(<ReactFlowProvider><PluginNode {...({id:'model',data,selected:false} as unknown as NodeProps)} /></ReactFlowProvider>);
    expect(view.container.querySelectorAll('.contract-port-handle')).toHaveLength(4);
    for (const id of ['environment', 'source', 'receivers']) expect(screen.getByLabelText(`input ${id}`)).toBeVisible();
    expect(screen.queryByRole('spinbutton')).toBeNull();
    fireEvent.click(screen.getByText('参数设置'));
    expect(screen.getByRole('spinbutton', { name: 'depth' })).toBeVisible();
    expect(view.container.querySelectorAll('.contract-port-handle')).toHaveLength(4);
  });
});
