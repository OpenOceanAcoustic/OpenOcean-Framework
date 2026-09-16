import { act, renderHook, waitFor } from '@testing-library/react';
import { QueryClient, QueryClientProvider } from '@tanstack/react-query';
import type { ReactNode } from 'react';
import { describe, expect, it, vi } from 'vitest';
import { getEvents, getReport, getRun, getSnapshot } from '../../api/client';
import { useRunObservation } from './useRunObservation';
vi.mock('../../api/client', () => ({
    getRun: vi.fn(), getSnapshot: vi.fn(), getReport: vi.fn(),
    getEvents: vi.fn(async (runId: string) => ({ run_id: runId, events: [], next_sequence: 0, exhausted: true })),
    getSimulationStatus: vi.fn(async () => ({})),
    getTraceEvents: vi.fn(async () => ({ events: [] })),
    pauseRun: vi.fn(), cancelRun: vi.fn(), resumeRun: vi.fn(),
}));
describe('run observation ownership', () => {
    it('discards old run artifacts after another run becomes active', async () => {
        let completeSnapshot!: (value: {
            ok: boolean;
            path: string;
            data: Record<string, unknown>;
        }) => void;
        const pendingSnapshot = new Promise<{
            ok: boolean;
            path: string;
            data: Record<string, unknown>;
        }>((resolve) => { completeSnapshot = resolve; });
        vi.mocked(getSnapshot).mockReturnValue(pendingSnapshot);
        vi.mocked(getReport).mockResolvedValue({ ok: true, path: 'old-report', content: 'old' });
        vi.mocked(getRun).mockImplementation(async (runId) => ({
            ok: true, run_id: runId, session_id: 'session', lifecycle: runId === 'old' ? 'completed' : 'running',
            snapshot_path: '', report_path: '', status: {}, result: {},
        }));
        const client = new QueryClient({ defaultOptions: { queries: { retry: false } } });
        const wrapper = ({ children }: {
            children: ReactNode;
        }) => <QueryClientProvider client={client}>{children}</QueryClientProvider>;
        const { result, unmount } = renderHook(() => useRunObservation({ dispatch: vi.fn(), appendLog: vi.fn(), appendError: vi.fn() }), { wrapper });
        act(() => result.current.setActiveRunId('old'));
        await waitFor(() => expect(getSnapshot).toHaveBeenCalledWith('old'));
        act(() => result.current.setActiveRunId('new'));
        await act(async () => {
            completeSnapshot({ ok: true, path: 'old-snapshot', data: { old: true } });
            await pendingSnapshot;
        });
        expect(result.current.snapshot).toBeNull();
        expect(result.current.report).toBeNull();
        unmount();
        client.clear();
    });
});

// The native event cursor is exclusive and names the last event consumed by this client.
it('does not skip the completion immediately following a polled start event', async () => {
    vi.mocked(getRun).mockResolvedValue({ ok: true, run_id: 'cursor', session_id: 'session', lifecycle: 'running', snapshot_path: '', report_path: '', status: {}, result: {} });
    vi.mocked(getEvents).mockImplementation(async (runId, sequence = 0) => ({
        ok: true, run_id: runId, event_count: 2, dropped_count: 0,
        next_sequence: sequence === 0 ? 1 : 2,
        exhausted: sequence !== 0,
        events: sequence === 0 ? [{ sequence: 1, node_id: 'source', type: 'task_started' }]
            : sequence === 1 ? [{ sequence: 2, node_id: 'source', type: 'task_completed' }] : [],
    }));
    const client = new QueryClient({ defaultOptions: { queries: { retry: false } } });
    const wrapper = ({ children }: { children: ReactNode }) => <QueryClientProvider client={client}>{children}</QueryClientProvider>;
    const { result, unmount } = renderHook(() => useRunObservation({ dispatch: vi.fn(), appendLog: vi.fn(), appendError: vi.fn() }), { wrapper });
    act(() => result.current.setActiveRunId('cursor'));
    await waitFor(() => expect(result.current.events.some(event => event.type === 'task_completed')).toBe(true));
    expect(result.current.events.map(event => event.sequence)).toEqual([1, 2]);
    expect(result.current.eventSequence).toBe(2);
    unmount(); client.clear();
});
