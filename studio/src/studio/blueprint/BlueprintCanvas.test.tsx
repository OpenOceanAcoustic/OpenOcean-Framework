import { fireEvent, render, screen } from '@testing-library/react';
import { describe, expect, it, vi } from 'vitest';

import { EdgeContextMenu } from './BlueprintCanvas';

describe('BlueprintCanvas', () => {
  it('deletes a backend connection from the edge context menu', () => {
    const edge = { id: 'edge-1', source: 'source', target: 'target' };
    const onDelete = vi.fn();
    render(<EdgeContextMenu edge={edge} position={{ x: 240, y: 160 }}
      disabled={false} onDelete={onDelete} onDismiss={vi.fn()} />);
    fireEvent.click(screen.getByRole('menuitem', { name: '删除连接' }));

    expect(onDelete).toHaveBeenCalledWith(edge);
  });
});
