import { act, renderHook, waitFor } from '@testing-library/react';
import { QueryClient, QueryClientProvider } from '@tanstack/react-query';
import type { ReactNode } from 'react';
import { describe, expect, it, vi } from 'vitest';
import { getReport, getRun, getSnapshot } from '../../api/client';
import { useRunObservation } from './useRunObservation';
vi.mock('../../api/client', () => ({
    getRun: vi.fn(), getSnapshot: vi.fn(), getReport: vi.fn(),
    getEvents: vi.fn(async (runId: string) => ({ run_id: runId, events: [], next_sequence: 0 })),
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
