import { useEffect, useState, type Dispatch } from 'react';
import { useMutation, useQuery } from '@tanstack/react-query';
import type { Node } from '@xyflow/react';
import { getDebugStatus, getDebugCallStack, getDebugWatchValues, debugAction, setDebugBreakpoints, setDebugWatches } from '../../api/client';
import type { PluginNodeData } from '../../components/PluginNode';
import type { SinkNodeData } from '../../components/SinkNode';
import type { StudioAction, StudioBreakpoint, StudioWatch } from '../studioState';
interface Dependencies {
    selectedNodeId: string;
    selectedNode: Node | undefined;
    activeAssetId: string;
    breakpoints: StudioBreakpoint[];
    watches: StudioWatch[];
    dispatch: Dispatch<StudioAction>;
    appendLog: (message: string) => void;
    appendError: (error: unknown) => void;
}
export function useDebugger({ selectedNodeId, selectedNode, activeAssetId, breakpoints, watches, dispatch, appendLog, appendError }: Dependencies) {
    const [debugSessionId, setDebugSessionId] = useState('');
    const debugStatusQuery = useQuery({
        queryKey: ['debug-status', debugSessionId],
        queryFn: ({ signal }) => getDebugStatus(debugSessionId, signal),
        enabled: Boolean(debugSessionId),
        refetchInterval: (query) => {
            const state = String((query.state.data?.debug as Record<string, unknown> | undefined)?.state ?? '');
            return state === 'running' ? 500 : false;
        },
        retry: false,
    });
    useEffect(() => {
        const debug = debugStatusQuery.data?.debug;
        if (!debugSessionId || debug?.state !== 'paused')
            return;
        let cancelled = false;
        void Promise.all([getDebugCallStack(debugSessionId), getDebugWatchValues(debugSessionId)])
            .then(([stack, watches]) => {
            if (cancelled)
                return;
            const frames = Array.isArray(stack.debug.frames) ? stack.debug.frames : [];
            dispatch({ type: 'call-stack/set', frames: frames.map((value, index) => {
                    const frame = value as Record<string, unknown>;
                    return {
                        id: String(frame.frame_id ?? index),
                        assetId: String(frame.asset_id ?? ''),
                        callableName: String(frame.asset_id ?? 'Blueprint callable'),
                        nodeId: String(frame.source_node_id ?? frame.current_node_id ?? ''),
                        callSite: String(frame.call_site_path ?? ''),
                    };
                }) });
            const values = Array.isArray(watches.debug.values) ? watches.debug.values : [];
            for (const item of values) {
                const value = item as Record<string, unknown>;
                dispatch({ type: 'watch/add', watch: {
                        id: String(value.watch_id ?? ''),
                        label: String(value.watch_id ?? 'watch'),
                        path: String(value.schema_id ?? ''),
                        status: value.pending ? 'pending' : 'committed',
                        preview: String(value.preview ?? ''),
                        digest: String(value.digest ?? ''),
                        bytes: Number(value.bytes ?? 0),
                        truncated: Boolean(value.truncated),
                    } });
            }
        })
            .catch((error) => {
            if (!cancelled)
                appendError(error);
        });
        return () => { cancelled = true; };
    }, [debugSessionId, debugStatusQuery.data?.debug, dispatch]);
    const debugActionMutation = useMutation({
        mutationFn: (action: 'continue' | 'step-into' | 'step-over' | 'step-event') => {
            if (!debugSessionId)
                throw new Error('no active debug session');
            return debugAction(debugSessionId, action);
        },
        onSuccess: () => void debugStatusQuery.refetch(),
        onError: appendError,
    });
    function addBreakpoint(boundary: 'before_node' | 'after_node' | 'event') {
        if (!selectedNodeId || boundary === 'event')
            return;
        const breakpoint = {
            id: `${boundary}.${selectedNodeId}`,
            nodeId: selectedNodeId,
            boundary,
            enabled: true,
            assetId: activeAssetId === 'scratch.local' ? undefined : activeAssetId,
        } as const;
        const next = [...breakpoints.filter((item) => item.id !== breakpoint.id), breakpoint];
        dispatch({ type: 'breakpoint/add', breakpoint });
        if (debugSessionId && debugStatusQuery.data?.debug.state === 'paused') {
            void setDebugBreakpoints(debugSessionId, next.map((item) => ({
                breakpoint_id: item.id, kind: item.boundary, node_id: item.nodeId, asset_id: item.assetId ?? '',
            }))).catch(appendError);
        }
    }
    function removeBreakpoint(id: string) {
        const next = breakpoints.filter((item) => item.id !== id);
        dispatch({ type: 'breakpoint/remove', breakpointId: id });
        if (debugSessionId && debugStatusQuery.data?.debug.state === 'paused') {
            void setDebugBreakpoints(debugSessionId, next.map((item) => ({
                breakpoint_id: item.id, kind: item.boundary, node_id: item.nodeId, asset_id: item.assetId ?? '',
            }))).catch(appendError);
        }
    }
    function addWatch() {
        if (!selectedNodeId || !selectedNode)
            return;
        const data = selectedNode.data as unknown as Partial<PluginNodeData & SinkNodeData>;
        const pinId = selectedNode.type === 'sinkNode'
            ? data.inputPinId
            : Array.isArray(data.inputs) ? data.inputs[0]?.id : undefined;
        if (!pinId) {
            appendLog(`error: selected node has no declared input socket: ${selectedNodeId}`);
            return;
        }
        const watch = {
            id: `${pinId}.${selectedNodeId}`,
            label: `${selectedNodeId}.${pinId}`,
            path: `${selectedNodeId}.${pinId}`,
            status: 'unavailable' as const,
            nodeId: selectedNodeId,
            pinId,
            fieldPath: '',
        };
        const next = [...watches.filter((item) => item.id !== watch.id), watch];
        dispatch({ type: 'watch/add', watch });
        if (debugSessionId && debugStatusQuery.data?.debug.state === 'paused') {
            void setDebugWatches(debugSessionId, next.map((item) => ({
                watch_id: item.id, kind: 'node_input', node_id: item.nodeId ?? '',
                pin_id: item.pinId ?? '', field_path: item.fieldPath ?? '',
            }))).catch(appendError);
        }
    }
    function removeWatch(id: string) {
        const next = watches.filter((item) => item.id !== id);
        dispatch({ type: 'watch/remove', watchId: id });
        if (debugSessionId && debugStatusQuery.data?.debug.state === 'paused') {
            void setDebugWatches(debugSessionId, next.map((item) => ({
                watch_id: item.id, kind: 'node_input', node_id: item.nodeId ?? '',
                pin_id: item.pinId ?? '', field_path: item.fieldPath ?? '',
            }))).catch(appendError);
        }
    }
    return { debugSessionId, debugStatusQuery, debugActionMutation, addBreakpoint, removeBreakpoint, addWatch, removeWatch, setDebugSessionId };
}
