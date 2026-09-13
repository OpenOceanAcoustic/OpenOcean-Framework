import { act, renderHook } from '@testing-library/react';
import { describe, expect, it, vi } from 'vitest';
import { applyGraphPatch, getBlueprintDocument } from '../../api/client';
import { useGraphEditing } from './useGraphEditing';
vi.mock('../../api/client', () => ({
    applyGraphPatch: vi.fn(), getBlueprintDocument: vi.fn(),
    connectBlueprintSockets: vi.fn(), connectExecSockets: vi.fn(), connectCompatibleFields: vi.fn(),
    recommendAdapters: vi.fn(), removeBlueprintConnection: vi.fn(), setGraphExecutionModel: vi.fn(), updateNodeFieldValue: vi.fn(),
}));
describe('authoring transaction ownership', () => {
    it('does not silently replay a stale patch over a newer revision', async () => {
        const conflict = new Error('revision conflicts');
        vi.mocked(applyGraphPatch).mockRejectedValue(conflict);
        vi.mocked(getBlueprintDocument).mockResolvedValue({
            ok: true, session_id: 'session', graph_revision: 8, graph_json: { id: 'graph' },
            blueprint_document_json: { format: 'openocean.blueprint_document', format_version: 1, revision: 8,
                content_digest: 'digest', graph: { id: 'graph' }, node_payloads: {}, parameters: {} },
        });
        const { result } = renderHook(() => useGraphEditing({ pluginMetadata: {}, graphEditDisabled: false,
            nodeTemplates: [], selectedNodeId: '', selectNode: vi.fn(), appendLog: vi.fn(), appendError: vi.fn() }));
        await act(async () => {
            await expect(result.current.applyRevisionedPatch([{ kind: 'remove_node', node_id: 'changed' }])).rejects.toBe(conflict);
        });
        expect(applyGraphPatch).toHaveBeenCalledTimes(1);
        expect(result.current.graphRevision).toBe(8);
    });
});

it('keeps ambiguity choices scoped to the asset session and rejects retired responses', async () => {
    let complete!: (value: Awaited<ReturnType<typeof import('../../api/client').connectCompatibleFields>>) => void;
    const api = await import('../../api/client');
    vi.mocked(api.connectCompatibleFields).mockImplementationOnce(() => new Promise(resolve => { complete = resolve; }));
    const { result } = renderHook(() => useGraphEditing({ pluginMetadata: {}, graphEditDisabled: false,
        nodeTemplates: [], selectedNodeId: 'target', selectNode: vi.fn(), appendLog: vi.fn(), appendError: vi.fn() }));
    let pending!: Promise<void>;
    await act(async () => { pending = result.current.connectAllCompatibleFields('source'); });
    await act(async () => { result.current.setSessionId('new-asset-session'); });
    await act(async () => {
        complete({ ok: true, session_id: 'retired', graph_revision: 99, graph_json: { id: 'retired' },
            connection_candidates: [{ source_pin_id: 'water', source_field: '', target_pin_id: 'env', target_field: '', status: 'ambiguous' }] });
        await pending;
    });
    expect(result.current.connectionChoices).toBeNull();
    expect(result.current.graphRevision).not.toBe(99);
});
