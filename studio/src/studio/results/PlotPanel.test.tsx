import { act, render, screen, waitFor } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { getOutputPreview } from '../../api/client';
import { PlotPanel } from './PlotPanel';
vi.mock('../../api/client', () => ({ getOutputPreview: vi.fn() }));
const content = (title: string) => JSON.stringify({
  format: 'openocean.scalar-grid.v1', title,
  x: { label: 'x', unit: 'm', values: [0] }, y: { label: 'y', unit: 'm', values: [0] },
  values: [1], valid: [true], value: { label: 'scalar', unit: '1', reference: 'explicit' },
});
const outputs = [{ id: 'node.result', schemaId: 'display', sizeBytes: 100, digest: 'a', preview: true }];
afterEach(() => vi.restoreAllMocks());
describe('standalone plot panel request ownership', () => {
  it('explains when a run has no explicitly presentable output', () => {
    render(<PlotPanel runId="run-without-grid" outputs={[]} />);

    expect(screen.getByText('当前运行没有可绘制结果')).toBeInTheDocument();
    expect(getOutputPreview).not.toHaveBeenCalled();
  });

  it('aborts and rejects late responses after switching runs', async () => {
    vi.spyOn(HTMLCanvasElement.prototype, 'getContext').mockReturnValue(null);
    let finish!: (response: { ok: boolean; path: string; data: Record<string, unknown> }) => void;
    const pending = new Promise<{ ok: boolean; path: string; data: Record<string, unknown> }>(resolve => { finish = resolve; });
    vi.mocked(getOutputPreview).mockImplementation((run) => run === 'old' ? pending :
      Promise.resolve({ ok: true, path: '', data: JSON.parse(content('Current run grid')) }));
    const { rerender } = render(<PlotPanel runId="old" outputs={outputs} />);
    await waitFor(() => expect(getOutputPreview).toHaveBeenCalled());
    const oldSignal = vi.mocked(getOutputPreview).mock.calls[0][2];
    rerender(<PlotPanel runId="new" outputs={outputs} />);
    await screen.findByText('Current run grid');
    expect(oldSignal?.aborted).toBe(true);
    await act(async () => { finish({ ok: true, path: '', data: JSON.parse(content('Stale grid')) }); await pending; });
    expect(screen.queryByText('Stale grid')).toBeNull();
    expect(screen.getByText('Current run grid')).toBeTruthy();
  });
});
