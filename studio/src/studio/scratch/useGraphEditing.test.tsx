import { act, renderHook } from '@testing-library/react';
import { describe, expect, it, vi } from 'vitest';
import { applyGraphPatch, getBlueprintDocument } from '../../api/client';
import type { BlueprintDocumentResponse, BlueprintNodeTemplate } from '../../api/client';
import { useGraphEditing } from './useGraphEditing';
vi.mock('../../api/client', () => ({
    applyGraphPatch: vi.fn(), getBlueprintDocument: vi.fn(),
    connectBlueprintSockets: vi.fn(), connectExecSockets: vi.fn(), connectCompatibleFields: vi.fn(),
    recommendAdapters: vi.fn(), removeBlueprintConnection: vi.fn(), setGraphExecutionModel: vi.fn(), updateNodeFieldValue: vi.fn(),
}));
describe('authoring transaction ownership', () => {
    it('activates a document with the templates loaded for that navigation', () => {
        const sourceTemplate = template('Source', 'output', 'output');
        const targetTemplate = template('Target', 'input', 'input');
        const document = {
            ok: true, session_id: 'project', graph_revision: 2,
            graph: {
                id: 'graph',
                nodes: [
                    { id: 'source', manifest_node_id: 'Source', plugin_id: 'plugin', plugin_version: '1', outputs: [{ id: 'output' }] },
                    { id: 'target', manifest_node_id: 'Target', plugin_id: 'plugin', plugin_version: '1', inputs: [{ id: 'input' }] },
                ],
                edges: [{ id: 'edge', from_node_id: 'source', from_pin_id: 'output', to_node_id: 'target', to_pin_id: 'input' }],
            },
            blueprint_document: { format: 'openocean.blueprint_document', format_version: 1, revision: 2,
                content_digest: 'digest', graph: { id: 'graph' }, node_payloads: {}, parameters: {} },
        } as BlueprintDocumentResponse;
        const { result } = renderHook(() => useGraphEditing({ pluginMetadata: {}, graphEditDisabled: false,
            nodeTemplates: undefined, selectedNodeId: '', selectNode: vi.fn(), appendLog: vi.fn(), appendError: vi.fn() }));

        act(() => result.current.activateDocument('project', document, {}, [sourceTemplate, targetTemplate]));

        expect(result.current.nodes.map(node => node.data)).toEqual(expect.arrayContaining([
            expect.objectContaining({ outputs: [expect.objectContaining({ id: 'output', wholeObject: true })] }),
            expect.objectContaining({ inputs: [expect.objectContaining({ id: 'input', wholeObject: true })] }),
        ]));
        expect(result.current.edges).toHaveLength(1);
        expect(result.current.edges[0].sourceHandle).toBeTruthy();
        expect(result.current.edges[0].targetHandle).toBeTruthy();
    });

    it('does not silently replay a stale patch over a newer revision', async () => {
        const conflict = new Error('revision conflicts');
        vi.mocked(applyGraphPatch).mockRejectedValue(conflict);
        vi.mocked(getBlueprintDocument).mockResolvedValue({
            ok: true, session_id: 'session', graph_revision: 8, graph: { id: 'graph' },
            blueprint_document: { format: 'openocean.blueprint_document', format_version: 1, revision: 8,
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

function template(manifestNodeId: string, direction: 'input' | 'output', pinId: string): BlueprintNodeTemplate {
    return {
        node_template_id: `plugin@1:${manifestNodeId}`,
        manifest_node_id: manifestNodeId,
        display_name: manifestNodeId,
        plugin_display_name: 'Plugin',
        plugin_id: 'plugin',
        plugin_version: '1',
        category: 'algorithm',
        node_role: 'algorithm',
        adapter_source_schema_id: '', adapter_target_schema_id: '',
        adapter_lossless: false, adapter_deterministic: true,
        adapter_stateful: false, adapter_streaming: false,
        sockets: [{
            socket_id: `${manifestNodeId}.${pinId}`,
            node_template_id: `plugin@1:${manifestNodeId}`,
            pin_id: pinId,
            field_path: '',
            direction,
            socket_kind: 'data',
            schema_id: 'schema',
            type_id: 'schema',
            value_type: 'object',
            unit: '', shape: [], semantic_tags: [], required: direction === 'input', widget: '',
            enum_values: [], default_value: '', connectable: true, group: '', importance: 'normal',
            display_name: pinId, description: '',
        }],
    };
}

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
        complete({ ok: true, session_id: 'retired', graph_revision: 99, graph: { id: 'retired' },
            connection_candidates: [{ source_pin_id: 'water', source_path: [], target_pin_id: 'env', target_path: [], status: 'ambiguous' }] });
        await pending;
    });
    expect(result.current.connectionChoices).toBeNull();
    expect(result.current.graphRevision).not.toBe(99);
});
