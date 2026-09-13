import { render } from '@testing-library/react';
import { describe, expect, it, vi } from 'vitest';
import { BlueprintCanvas } from './BlueprintCanvas';

const captures = vi.hoisted(() => ({ props: {} as Record<string, unknown> }));
vi.mock('@xyflow/react', () => ({
  ReactFlow: (props: Record<string, unknown>) => { captures.props = props; return <div />; },
  Background: () => null, Controls: () => null, MiniMap: () => null, BackgroundVariant: { Dots: 'dots' },
}));

describe('installed graph read-only boundary', () => {
  it('blocks native drag, connect, reconnect, keyboard delete and change handlers', () => {
    render(<BlueprintCanvas nodes={[]} edges={[]} nodeTypes={{}} readOnly
      onNodesChange={vi.fn()} onEdgesChange={vi.fn()} onNodeSelect={vi.fn()}
      onConnect={vi.fn()} onEdgesDelete={vi.fn()} />);
    expect(captures.props).toMatchObject({ zoomOnDoubleClick: false, nodesDraggable: false, nodesConnectable: false,
      edgesReconnectable: false, deleteKeyCode: null, onNodesChange: undefined,
      onEdgesChange: undefined, onConnect: undefined, onEdgesDelete: undefined });
  });
});
