import { fireEvent, render, screen } from '@testing-library/react';
import { describe, expect, it, vi } from 'vitest';
import { CommonParameters } from './CommonParameters';
import type { PluginNodeData, PortFieldView } from './PluginNode';

describe('common physical parameter editing', () => {
  it('commits a declared parent array while preserving unrelated data', () => {
    const commit = vi.fn();
    const field: PortFieldView = { id: 'positions', path: ['positions'], label: 'Positions',
      type: 'json', required: true, group: '', visibility: 'normal', widget: 'array', connectable: false,
      form: { type: 'array', items: { type: 'object', fields: {
        depth: { type: 'float64', required: true }, north: { type: 'float64', required: true } } } } };
    const payload = { positions: [{ depth: 1000, north: 42 }], other: 'preserve' };
    const node: PluginNodeData = { nodeId: 'source', label: 'Source', inputs: [], outputs: [], payload,
      parameters: [{ id: 'options', label: 'Options', schemaId: 'fixture', fields: [field] }],
      cardParameters: { controls: [{ kind: 'number', path: ['positions', 0, 'depth'],
        label: '声源深度', unit: 'm', scale: 1, singleItem: true }] }, onFieldValueChange: commit };
    const view = render(<CommonParameters node={node} />);
    const input = screen.getByRole('spinbutton', { name: '声源深度' });
    fireEvent.change(input, { target: { value: '1200' } }); fireEvent.blur(input);
    expect(commit).toHaveBeenCalledWith('source', 'options', field, [{ depth: 1200, north: 42 }]);
    expect(payload).toEqual({ positions: [{ depth: 1000, north: 42 }], other: 'preserve' });
    view.rerender(<CommonParameters node={{ ...node, payload: { positions: [...payload.positions, { depth: 20, north: 0 }] } }} />);
    expect(screen.queryByRole('spinbutton')).toBeNull();
    expect(screen.getByText(/包含多项/)).toBeInTheDocument();
  });
});
