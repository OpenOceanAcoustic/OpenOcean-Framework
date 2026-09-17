import { legacyFieldPath, type SocketHandleRegistry } from '../../blueprint/fieldPath';
import { RequestScope } from "./requestScope";
import { useEffect, useMemo, useRef, useState } from 'react';
import { type Connection, type Edge, type Node, useEdgesState, useNodesState } from '@xyflow/react';
import { applyGraphPatch, connectBlueprintSockets, connectExecSockets, connectCompatibleFields, getBlueprintDocument, recommendAdapters, removeBlueprintConnection, setGraphExecutionModel, updateNodeFieldValue, type PluginInspectResponse, type BlueprintDocumentResponse, type ConnectionCandidate } from '../../api/client';
import { initialEdges, initialNodes } from '../../blueprint/initialGraph';
import { normalizeFieldInput, parseFieldHandle, setPathValue } from '../../blueprint/schemaInterpreter';
import { graphToReactFlow } from '../../blueprint/toReactFlow';
import { AuthoringQueue } from '../authoringQueue';
import { type PluginNodeData, type PortFieldView } from '../../components/PluginNode';
import { type FlowNodeData } from '../../components/FlowNode';
import type { NodeTemplateResponse } from '../../api/client';
interface Dependencies {
    pluginMetadata: Record<string, PluginInspectResponse>;
    graphEditDisabled: boolean;
    appendLog: (message: string) => void;
    nodeTemplates: NodeTemplateResponse["templates"] | undefined;
    appendError: (error: unknown) => void;
    selectedNodeId: string;
    selectNode: (nodeId: string) => void;
}
export function useGraphEditing({ pluginMetadata, graphEditDisabled, appendLog, nodeTemplates, appendError, selectedNodeId, selectNode }: Dependencies) {
    const [nodes, updateNodes, onNodesChange] = useNodesState(initialNodes);
    const [edges, updateEdges, onEdgesChange] = useEdgesState(initialEdges);
    const [sessionId, updateSessionId] = useState(`ui.scratch.${Date.now()}`);
    const [graphRevision, updateGraphRevision] = useState(0);
    const [connectionChoices, setConnectionChoices] = useState<{ sourceNodeId: string; targetNodeId: string; revision: number; candidates: ConnectionCandidate[] } | null>(null);
    const [executionModel, updateExecutionModel] = useState<'dataflow' | 'hybrid_token'>('dataflow');
    const requests = useRef(new RequestScope()).current;
    const graphRevisionRef = useMemo(() => ({ current: graphRevision }), [sessionId]);
    const authoringQueueRef = useMemo(() => ({ current: new AuthoringQueue(requests.capture()) }), [sessionId]);
    const [nodePayloadDrafts, updateNodePayloadDrafts] = useState<Record<string, Record<string, unknown>>>({});
    const currentSession = useRef(sessionId);
    const isCurrent = requests.capture();
    useEffect(() => () => requests.invalidate(), [requests]);
    function setSessionId(next: string) {
        if (currentSession.current !== next)
            requests.invalidate();
        currentSession.current = next;
        updateSessionId(next);
        setConnectionChoices(null);
    }
    const setNodes: typeof updateNodes = (value) => {
        if (isCurrent())
            updateNodes(value);
    };
    const setEdges: typeof updateEdges = (value) => {
        if (isCurrent())
            updateEdges(value);
    };
    const setGraphRevision: typeof updateGraphRevision = (value) => {
        if (isCurrent())
            updateGraphRevision(value);
    };
    const setExecutionModel: typeof updateExecutionModel = (value) => {
        if (isCurrent())
            updateExecutionModel(value);
    };
    const setNodePayloadDrafts: typeof updateNodePayloadDrafts = (value) => {
        if (isCurrent())
            updateNodePayloadDrafts(value);
    };
    function activateDocument(nextSession: string, document: BlueprintDocumentResponse,
        metadata: Record<string, PluginInspectResponse> = pluginMetadata,
        templates: NodeTemplateResponse['templates'] | undefined = nodeTemplates) {
        const payloads = document.blueprint_document.node_payloads as Record<string, Record<string, unknown>>;
        const converted = graphToReactFlow(document.graph, { sessionId: nextSession,
            pluginMetadata: metadata, nodeTemplates: templates, payloadDrafts: payloads });
        setSessionId(nextSession);
        updateNodes(converted.nodes);
        updateEdges(converted.edges);
        updateNodePayloadDrafts(payloads);
        updateGraphRevision(document.graph_revision);
        updateExecutionModel(document.graph.execution_model ?? 'dataflow');
        // The next render initializes that session's independent revision/queue.
        if (nextSession === sessionId)
            graphRevisionRef.current = document.graph_revision;
        return converted;
    }
    function recordGraphRevision(revision: number) {
        graphRevisionRef.current = revision;
        setGraphRevision(revision);
    }
    async function changeExecutionModel(value: 'dataflow' | 'hybrid_token') {
        if (graphEditDisabled)
            return appendLog('execution model update blocked: active run');
        try {
            const document = await authoringQueueRef.current.run(() => setGraphExecutionModel(sessionId, value, graphRevisionRef.current));
            const payloads = document.blueprint_document.node_payloads as Record<string, Record<string, unknown>>;
            const converted = graphToReactFlow(document.graph, { sessionId,
                pluginMetadata,
                payloadDrafts: payloads,
                nodeTemplates: nodeTemplates,
            });
            setNodes(converted.nodes);
            setEdges(converted.edges);
            setNodePayloadDrafts(payloads);
            setExecutionModel(value);
            recordGraphRevision(document.graph_revision);
            appendLog(`execution model ${value}`);
        }
        catch (error) {
            appendError(error);
        }
    }
    async function applyRevisionedPatch(operations: Array<Record<string, unknown>>) {
        try {
            const result = await applyGraphPatch(sessionId, operations, graphRevisionRef.current);
            recordGraphRevision(result.graph_revision);
            return result;
        }
        catch (error) {
            const message = error instanceof Error ? error.message : '';
            if (!message.includes('revision conflicts'))
                throw error;
            const current = await getBlueprintDocument(sessionId);
            recordGraphRevision(current.graph_revision);
            appendLog(`blueprint revision conflict at ${current.graph_revision}; review the current graph before retrying`);
            throw error;
        }
    }
    function updateSelectedNodePayload(field: PortFieldView, rawValue: unknown) {
        if (!selectedNodeId)
            return;
        setNodePayloadDrafts((current) => {
            const base = structuredClone(current[selectedNodeId] ?? {});
            setPathValue(base, field.path ?? legacyFieldPath(field.id), normalizeFieldInput(field, rawValue));
            return { ...current, [selectedNodeId]: base };
        });
    }
    async function applySelectedNodePayload() {
        if (!selectedNodeId)
            return;
        try {
            await applyRevisionedPatch([{ kind: 'set_node_payload_json', node_id: selectedNodeId, payload: nodePayloadDrafts[selectedNodeId] ?? {} }]);
            appendLog(`node payload updated ${selectedNodeId}`);
        }
        catch (error) {
            appendError(error);
        }
    }
    async function persistNodePosition(node: Node) {
        if (graphEditDisabled)
            return;
        const current = (node.data.authoringMetadata ?? {}) as Record<string, unknown>;
        const metadata = {
            position_x: node.position.x,
            position_y: node.position.y,
            comment: typeof current.comment === 'string' ? current.comment : '',
            ui: typeof current.ui === 'object' && current.ui !== null ? current.ui : {},
        };
        try {
            const result = await applyRevisionedPatch([{
                    kind: 'set_node_metadata',
                    node_id: node.id,
                    metadata,
                }]);
            setNodes((currentNodes) => currentNodes.map((item) => item.id === node.id
                ? { ...item, data: { ...item.data, authoringMetadata: metadata } }
                : item));
            appendLog(`node position saved ${node.id}`);
        }
        catch (error) {
            appendError(error);
        }
    }
    async function connectFields(connection: Connection) {
        if (graphEditDisabled)
            return appendLog('field connection blocked: active run');
        const sourceNode = nodes.find((node) => node.id === connection.source);
        const targetNode = nodes.find((node) => node.id === connection.target);
        const sourceExec = isExecHandle(sourceNode, connection.sourceHandle, 'output');
        const targetExec = isExecHandle(targetNode, connection.targetHandle, 'input');
        if (sourceExec || targetExec) {
            if (!sourceExec || !targetExec || !connection.source || !connection.target ||
                !connection.sourceHandle || !connection.targetHandle) {
                return appendLog('execution connection rejected: both endpoints must be exec sockets');
            }
            try {
                const result = await connectExecSockets(sessionId, {
                    source_node_id: connection.source,
                    source_pin_id: parseFieldHandle(connection.sourceHandle, sourceNode?.data.handleRegistry as SocketHandleRegistry)?.pin ?? '',
                    target_node_id: connection.target,
                    target_pin_id: parseFieldHandle(connection.targetHandle, targetNode?.data.handleRegistry as SocketHandleRegistry)?.pin ?? '',
                });
                const converted = graphToReactFlow(result.graph, { sessionId, pluginMetadata, nodeTemplates: nodeTemplates });
                setNodes(converted.nodes);
                setEdges(converted.edges);
                recordGraphRevision(result.graph_revision);
                appendLog(`execution linked ${connection.sourceHandle} -> ${connection.targetHandle}`);
            }
            catch (error) {
                appendError(error);
                await reloadCurrentDocument();
            }
            return;
        }
        const sourceHandle = parseFieldHandle(connection.sourceHandle, nodes.find(n => n.id === connection.source)?.data.handleRegistry as SocketHandleRegistry | undefined);
        const targetHandle = parseFieldHandle(connection.targetHandle, nodes.find(n => n.id === connection.target)?.data.handleRegistry as SocketHandleRegistry | undefined);
        if (!connection.source || !connection.target || !sourceHandle || !targetHandle)
            return appendLog('field connection ignored: missing endpoint');
        try {
            const result = await connectBlueprintSockets(sessionId, {
                source_node_id: connection.source,
                source_pin_id: sourceHandle.pin,
                source_path: [...sourceHandle.path],
                target_node_id: connection.target,
                target_pin_id: targetHandle.pin,
                target_path: [...targetHandle.path],
            });
            const converted = graphToReactFlow(result.graph, { sessionId, pluginMetadata, nodeTemplates: nodeTemplates });
            setNodes(converted.nodes);
            setEdges(converted.edges);
            recordGraphRevision(result.graph_revision);
            appendLog(`field linked ${sourceHandle.path.map(String).join(' / ')} -> ${targetHandle.path.map(String).join(' / ')}`);
        }
        catch (error) {
            appendError(error);
            const sourceData = sourceNode?.data as unknown as Partial<PluginNodeData>;
            const targetData = targetNode?.data as unknown as Partial<PluginNodeData>;
            const sourceSchema = sourceData.outputs?.find((port) => port.id === sourceHandle.pin)?.schemaId;
            const targetSchema = targetData.inputs?.find((port) => port.id === targetHandle.pin)?.schemaId;
            if (sourceSchema && targetSchema) {
                try {
                    const suggestions = await recommendAdapters(sourceSchema, targetSchema);
                    if (suggestions.recommendations.length > 0) {
                        appendLog(`adapter candidates: ${suggestions.recommendations.map((item) => item.display_name).join(', ')}`);
                    }
                    else {
                        appendLog(`no installed adapter for ${sourceSchema} -> ${targetSchema}`);
                    }
                }
                catch (recommendationError) {
                    appendError(recommendationError);
                }
            }
            await reloadCurrentDocument();
        }
    }
    async function connectAllCompatibleFields(sourceNodeId: string, selection?: ConnectionCandidate) {
        if (!selectedNodeId || graphEditDisabled)
            return appendLog('compatible connection blocked: active run');
        try {
            const expected = selection ? connectionChoices?.revision : graphRevisionRef.current;
            if (selection && connectionChoices?.targetNodeId !== selectedNodeId) return;
            const result = await authoringQueueRef.current.run(() => connectCompatibleFields(
                sessionId, sourceNodeId, selectedNodeId, expected, selection ? [selection] : []));
            if (!isCurrent()) return;
            setConnectionChoices({ sourceNodeId, targetNodeId: selectedNodeId, revision: result.graph_revision,
                candidates: (result.connection_candidates ?? []).filter(c => c.status === "ambiguous" || c.status === "adapter_required" || c.status === "incompatible") });
            const converted = graphToReactFlow(result.graph, { sessionId, pluginMetadata, nodeTemplates: nodeTemplates });
            setNodes(converted.nodes);
            setEdges(converted.edges);
            recordGraphRevision(result.graph_revision);
            appendLog(`compatible fields linked ${sourceNodeId} -> ${selectedNodeId} (${result.affected_binding_count ?? 0})`);
        }
        catch (error) {
            appendError(error);
            await reloadCurrentDocument();
        }
    }
    async function deleteConnections(deletedEdges: Edge[]) {
        if (graphEditDisabled) {
            appendLog('connection deletion blocked: active run');
            return reloadCurrentDocument();
        }
        try {
            let mutation = null;
            const backendEdgeIds = new Set(deletedEdges.map((edge) => typeof edge.data?.backendEdgeId === 'string' ? edge.data.backendEdgeId : edge.id));
            for (const edgeId of backendEdgeIds) {
                mutation = await removeBlueprintConnection(sessionId, edgeId);
            }
            if (!mutation)
                return;
            const converted = graphToReactFlow(mutation.graph, { sessionId,
                pluginMetadata,
                payloadDrafts: nodePayloadDrafts,
                nodeTemplates: nodeTemplates,
            });
            setNodes(converted.nodes);
            setEdges(converted.edges);
            recordGraphRevision(mutation.graph_revision);
            appendLog(`connection deleted ${deletedEdges.map((edge) => edge.id).join(', ')}`);
        }
        catch (error) {
            appendError(error);
            await reloadCurrentDocument();
        }
    }
    async function reloadCurrentDocument() {
        try {
            const document = await getBlueprintDocument(sessionId);
            const payloads = document.blueprint_document.node_payloads as Record<string, Record<string, unknown>>;
            const converted = graphToReactFlow(document.graph, { sessionId,
                pluginMetadata,
                payloadDrafts: payloads,
                nodeTemplates: nodeTemplates,
            });
            setNodes(converted.nodes);
            setEdges(converted.edges);
            setNodePayloadDrafts(payloads);
            setExecutionModel(document.graph.execution_model ?? 'dataflow');
            recordGraphRevision(document.graph_revision);
        }
        catch (error) {
            appendError(error);
        }
    }
    async function updateInlineField(nodeId: string, pinId: string, field: PortFieldView, value: unknown) {
        if (graphEditDisabled)
            return appendLog('field edit blocked: active run');
        setNodePayloadDrafts((current) => {
            const payload = structuredClone(current[nodeId] ?? {});
            setPathValue(payload, field.path ?? legacyFieldPath(field.id), value);
            return { ...current, [nodeId]: payload };
        });
        try {
            const mutation = await updateNodeFieldValue(sessionId, nodeId, pinId, field.path ?? legacyFieldPath(field.id), value);
            recordGraphRevision(mutation.graph_revision);
            appendLog(`field updated ${nodeId}.${field.id}`);
        }
        catch (error) {
            appendError(error);
            await reloadCurrentDocument();
        }
    }
    async function deleteNode(nodeId: string) {
        if (graphEditDisabled)
            return appendLog('node deletion blocked: active run');
        const label = nodes.find((node) => node.id === nodeId)?.data.label;
        if (!window.confirm(`确定删除节点“${String(label ?? nodeId)}”及其全部连线吗？`))
            return;
        try {
            await applyRevisionedPatch([{ kind: 'remove_node', node_id: nodeId }]);
            const document = await getBlueprintDocument(sessionId);
            const payloads = document.blueprint_document.node_payloads as Record<string, Record<string, unknown>>;
            const converted = graphToReactFlow(document.graph, { sessionId, pluginMetadata, payloadDrafts: payloads, nodeTemplates: nodeTemplates });
            setNodes(converted.nodes);
            setEdges(converted.edges);
            setNodePayloadDrafts(payloads);
            recordGraphRevision(document.graph_revision);
            if (selectedNodeId === nodeId)
                selectNode('');
            appendLog(`node deleted ${nodeId}`);
        }
        catch (error) {
            appendError(error);
        }
    }
    async function updateNodeInstanceAlias(nodeId: string, alias: string) {
        if (graphEditDisabled)
            return appendLog('node alias update blocked: active run');
        const node = nodes.find((item) => item.id === nodeId);
        if (!node)
            return appendLog(`error: node not found ${nodeId}`);
        const current = (node.data.authoringMetadata ?? {}) as Record<string, unknown>;
        const currentUi = typeof current.ui === 'object' && current.ui !== null
            ? { ...current.ui as Record<string, unknown> }
            : {};
        const normalized = alias.trim();
        if (normalized)
            currentUi.instance_alias = normalized;
        else
            delete currentUi.instance_alias;
        try {
            await applyRevisionedPatch([{
                    kind: 'set_node_metadata',
                    node_id: nodeId,
                    metadata: { ...current, ui: currentUi },
                }]);
            const document = await getBlueprintDocument(sessionId);
            const payloads = document.blueprint_document.node_payloads as Record<string, Record<string, unknown>>;
            const converted = graphToReactFlow(document.graph, { sessionId,
                pluginMetadata,
                payloadDrafts: payloads,
                nodeTemplates: nodeTemplates,
            });
            setNodes(converted.nodes);
            setEdges(converted.edges);
            setNodePayloadDrafts(payloads);
            recordGraphRevision(document.graph_revision);
            selectNode(nodeId);
            appendLog(normalized ? `node alias updated ${nodeId}` : `node alias cleared ${nodeId}`);
        }
        catch (error) {
            appendError(error);
        }
    }
    function isExecHandle(node: Node | undefined, handleId: string | null | undefined, direction: 'input' | 'output'): boolean {
        if (!node || !handleId)
            return false;
        const data = node.data as unknown as Partial<FlowNodeData & PluginNodeData>;
        if (Array.isArray(data.sockets)) {
            return data.sockets.some((socket) => socket.handle_id === handleId &&
                socket.direction === direction &&
                socket.socket_kind === 'exec');
        }
        const sockets = direction === 'input' ? data.execInputs : data.execOutputs;
        return sockets?.some((socket) => socket.handle_id === handleId) ?? false;
    }
    return { connectionChoices: connectionChoices?.targetNodeId === selectedNodeId ? connectionChoices : null, activateDocument, nodes, setNodes, onNodesChange, edges, setEdges, onEdgesChange, sessionId, setSessionId, graphRevision, setGraphRevision, executionModel, setExecutionModel, graphRevisionRef, authoringQueueRef, nodePayloadDrafts, setNodePayloadDrafts, recordGraphRevision, changeExecutionModel, applyRevisionedPatch, updateSelectedNodePayload, applySelectedNodePayload, persistNodePosition, connectFields, connectAllCompatibleFields, deleteConnections, reloadCurrentDocument, updateInlineField, deleteNode, updateNodeInstanceAlias };
}
