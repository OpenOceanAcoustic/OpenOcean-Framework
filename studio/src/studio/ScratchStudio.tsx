import { ownsRunAdmission, needsReconciliation } from "./scratch/runObservationState";
import { SocketHandleRegistry } from '../blueprint/fieldPath';
import { useCompositePackages } from './scratch/useCompositePackages';
import { RequestScope } from "./scratch/requestScope";
import { useDebugger } from './scratch/useDebugger';
import { useOperationLog } from './scratch/useOperationLog';
import { usePluginLibrary } from './scratch/usePluginLibrary';
import { useRunObservation } from './scratch/useRunObservation';
import { useProjectWorkspace } from './scratch/useProjectWorkspace';
import { useStartupWorkspace } from './scratch/useStartupWorkspace';
import { useGraphEditing } from './scratch/useGraphEditing';
import { loadGraphPluginMetadata } from '../blueprint/loadPluginMetadata';
import { useEffect, useMemo, useRef, useState } from 'react';
import { useMutation, useQuery } from '@tanstack/react-query';
import { type Node, type Viewport } from '@xyflow/react';
import '@xyflow/react/dist/style.css';
import { bindSessionToAsset, createSession, createNodeFromTemplate, updatePluginReference, createFlowNode, fetchContract, getBlueprintDocument, getProjectAssetViewState, putProjectAssetViewState, inspectPlugin, installPlugin, listPlugins, loadInstalledSample, startDebugRun, startRun, validateGraph, type PluginInspectResponse, type ProjectAssetEntry, type ProjectAssetViewState } from '../api/client';
import { payloadDraftsForNodes } from '../blueprint/schemaInterpreter';
import { graphToReactFlow, pluginKey } from '../blueprint/toReactFlow';
import { preflightBlueprint } from './blueprint/preflight';
import { PluginNode, type PluginNodeData } from '../components/PluginNode';
import { FlowNode, type FlowNodeData } from '../components/FlowNode';
import { SinkNode } from '../components/SinkNode';
import { Toolbar } from '../components/Toolbar';
import { ValueControlNode } from '../components/ValueControlNode';
import { BlueprintCanvas } from './blueprint/BlueprintCanvas';
import { BreakpointsPanel } from './panels/BreakpointsPanel';
import { CallStackPanel } from './panels/CallStackPanel';
import { HistoryPanel, OutputPanel, ProblemsPanel } from './panels/BottomPanels';
import { ScratchInspectorPanel } from './panels/ScratchInspectorPanel';
import { SimulationPanel } from './panels/SimulationPanel';
import { TracePanel } from './panels/TracePanel';
import { WatchPanel } from './panels/WatchPanel';
import { PlotPanel } from './results/PlotPanel';
import { ProjectExplorer } from './project/ProjectExplorer';
import { CompositeExplorer, type CompositeLocation } from './project/CompositeExplorer';
import { PluginReferencePanel } from './project/PluginReferencePanel';
import { diagnosticProblems, frameSourceLocation } from './diagnosticNavigation';
import { CompositePublishPanel, type CompositePublicPortCandidate } from './project/CompositePublishPanel';
import { mapRuntimeEventsToNodeStates } from './runtimeStatus';
import { ScratchNodeLibrary } from './scratch/ScratchNodeLibrary';
import { enrichNodeData, handlesFromEdges, parseSnapshotSummary, toTraceEvents } from './scratch/scratchModel';
import { useStudio } from './StudioContext';
import { StudioShell } from './StudioShell';
import type { StudioProblem, StudioSimulationStatus } from './studioState';
export function ScratchStudio() {
    const { state: studioState, dispatch } = useStudio();
    const navigationRequests = useRef(new RequestScope()).current;
    const viewIdentity = `${studioState.activeAssetId}`;
    const lastView = useRef(viewIdentity);
    if (lastView.current !== viewIdentity) {
        navigationRequests.invalidate();
        lastView.current = viewIdentity;
    }
    useEffect(() => () => navigationRequests.invalidate(), [navigationRequests]);
    const [pluginMetadata, setPluginMetadata] = useState<Record<string, PluginInspectResponse>>({});
    const [validationProblems, setValidationProblems] = useState<StudioProblem[]>([]);
    const [localCallTrail, setLocalCallTrail] = useState<ProjectAssetEntry[]>([]);
    const [assetViewStates, setAssetViewStates] = useState<Record<string, ProjectAssetViewState>>({});
    const viewportSaveTimers = useRef<Record<string, number>>({});
    useEffect(() => () => {
        Object.values(viewportSaveTimers.current).forEach((timer) => window.clearTimeout(timer));
    }, []);
    const { operationLog, setOperationLog, appendLog, appendError } = useOperationLog({});
    const { apkgPath, setApkgPath, selectedPluginId, setSelectedPluginId, selectedPluginVersion, setSelectedPluginVersion, pluginsQuery, nodeTemplatesQuery, selectedPlugin, installMutation, uploadMutation } = usePluginLibrary({ appendLog, appendError });
    const { activeRunId, setActiveRunId, eventSequence, setEventSequence, events, setEvents, snapshot, setSnapshot, report, setReport, previewMode, setPreviewMode, autoLoadedRunId, setAutoLoadedRunId, consoleLoadedRunId, setConsoleLoadedRunId, runQuery, eventsQuery, simulationQuery, traceQuery, pauseMutation, cancelMutation, resumeMutation, snapshotMutation, reportMutation, beginRun } = useRunObservation({ appendLog, dispatch, appendError });
    const { createAssetMutation, undoMutation, redoMutation, projectRoot, setProjectRoot, project, setProject, projectAssetsQuery, projectHistoryQuery, createProjectMutation, openProjectMutation } = useProjectWorkspace({ refreshProjectAssetDocument, dispatch, appendLog, appendError });
    const { compositeView, compositeLocation, compositePublishAsset, deriveCompositeMutation, buildCompositeMutation, publishCompositeMutation, inspectCompositeNode, setCompositeView, setCompositeLocation, setCompositePublishAsset } = useCompositePackages({ project, getNodes: () => nodes, nodeTemplates: nodeTemplatesQuery.data?.templates, refetchAssets: () => projectAssetsQuery.refetch(), refreshHistory: () => projectHistoryQuery.refetch(), openProjectAsset, navigationRequests, appendLog, appendError });
    const { connectionChoices, activateDocument, nodes, setNodes, onNodesChange, edges, setEdges, onEdgesChange, sessionId, setSessionId, graphRevision, setGraphRevision, executionModel, setExecutionModel, graphRevisionRef, authoringQueueRef, nodePayloadDrafts, setNodePayloadDrafts, recordGraphRevision, changeExecutionModel, applyRevisionedPatch, updateSelectedNodePayload, applySelectedNodePayload, persistNodePosition, connectFields, connectAllCompatibleFields, deleteConnections, reloadCurrentDocument, updateInlineField, deleteNode, updateNodeInstanceAlias } = useGraphEditing({ pluginMetadata, graphEditDisabled: Boolean(compositeView) || ownsRunAdmission(runQuery.data), appendLog, nodeTemplates: nodeTemplatesQuery.data?.templates, appendError, selectedNodeId: studioState.selectedNodeId, selectNode });
    const contractQuery = useQuery({ queryKey: ['contract'], queryFn: ({ signal }) => fetchContract(signal), retry: 1 });
    useStartupWorkspace({
        ready: Boolean(contractQuery.data && nodeTemplatesQuery.data), projectRoot, openedProjectRoot: project?.root,
        activeAssetId: studioState.activeAssetId, assets: projectAssetsQuery.data?.assets,
        assetsError: projectAssetsQuery.error,
        openProject: () => openProjectMutation.mutate(), openAsset: openProjectAsset, onError: appendError,
    });
    useEffect(() => {
        if (project)
            return;
        dispatch({
            type: 'asset/open',
            asset: {
                assetId: 'scratch.local',
                name: '临时蓝图',
                assetType: 'scratch',
                sessionId,
                revision: graphRevision,
                digest: '',
            },
        });
    }, [dispatch, graphRevision, project, sessionId]);
    useEffect(() => {
        const assetId = studioState.activeAssetId;
        if (!project || !assetId || assetId === 'scratch.local')
            return;
        setAssetViewStates((known) => {
            const current = known[assetId];
            if (!current || current.selected_node_id === studioState.selectedNodeId)
                return known;
            const next = { ...current, selected_node_id: studioState.selectedNodeId };
            void putProjectAssetViewState(project.project_id, assetId, next).catch(appendError);
            return { ...known, [assetId]: next };
        });
    }, [appendError, project, studioState.activeAssetId, studioState.selectedNodeId]);
    useEffect(() => {
        if (!project || !studioState.activeAssetId || studioState.activeAssetId === 'scratch.local')
            return;
        const activeAsset = studioState.openAssets.find((asset) => asset.assetId === studioState.activeAssetId);
        if (!activeAsset || activeAsset.sessionId === sessionId)
            return;
        let canceled = false;
        void (async () => {
            try {
                const document = await getBlueprintDocument(activeAsset.sessionId);
                const [metadata, templates, viewState] = await Promise.all([
                    loadGraphPluginMetadata(document.graph, pluginMetadata),
                    loadNodeTemplatesForActivation(),
                    getProjectAssetViewState(project.project_id, activeAsset.assetId),
                ]);
                if (canceled)
                    return;
                setPluginMetadata((known) => ({ ...known, ...metadata }));
                setAssetViewStates((known) => ({ ...known, [activeAsset.assetId]: viewState }));
                const converted = activateDocument(activeAsset.sessionId, document, metadata, templates);
                selectNode(converted.nodes.some((node) => node.id === viewState.selected_node_id)
                    ? viewState.selected_node_id : converted.nodes[0]?.id ?? '');
                appendLog(`asset activated ${activeAsset.name}`);
            }
            catch (error) {
                if (!canceled)
                    appendError(error);
            }
        })();
        return () => {
            canceled = true;
        };
    }, [project, studioState.activeAssetId, studioState.openAssets]);
    useEffect(() => {
        dispatch({ type: 'service/set-health', health: contractQuery.error ? 'degraded' : contractQuery.data ? 'ready' : 'connecting' });
    }, [contractQuery.data, contractQuery.error, dispatch]);
    const nodeTypes = useMemo(() => ({
        pluginNode: PluginNode,
        flowNode: FlowNode,
        valueControlNode: ValueControlNode,
        sinkNode: SinkNode,
    }), []);
    const run = runQuery.data;
    const resultSummary = useMemo(() => parseSnapshotSummary(snapshot?.data), [snapshot]);
    const selectedNodeId = studioState.selectedNodeId;
    const selectedNode = nodes.find((node) => node.id === selectedNodeId);
    const { debugSessionId, debugStatusQuery, debugActionMutation, addBreakpoint, removeBreakpoint, addWatch, removeWatch, setDebugSessionId } = useDebugger({ selectedNodeId, selectedNode, activeAssetId: studioState.activeAssetId, breakpoints: studioState.breakpoints, watches: studioState.watches, dispatch, appendLog, appendError });
    const debugState = String(debugStatusQuery.data?.debug.state ?? '');
    const selectedPayloadDraft = selectedNodeId ? nodePayloadDrafts[selectedNodeId] ?? {} : {};
    const compatibleSources = useMemo(() => {
        if (!selectedNodeId)
            return [];
        const ids = nodes.filter(node => node.id !== selectedNodeId && node.type === "pluginNode").map(node => node.id);
        return ids.map((id) => ({ id, label: nodes.find((node) => node.id === id)?.data.label as string || id }));
    }, [edges, nodes, selectedNodeId]);
    const graphEditDisabled = Boolean(compositeView) || ownsRunAdmission(run);
    const connectedHandlesByNode = useMemo(() => handlesFromEdges(edges), [edges]);
    const selectedConnectedHandles = selectedNodeId
        ? connectedHandlesByNode.get(selectedNodeId) ?? new Set<string>()
        : new Set<string>();
    const runtimeStates = useMemo(() => mapRuntimeEventsToNodeStates(events), [events]);
    const flowNodes = nodes.map((node) => enrichNodeData(node, nodePayloadDrafts[node.id] ?? {}, connectedHandlesByNode.get(node.id) ?? new Set<string>(), graphEditDisabled, runtimeStates, updateInlineField, deleteNode, inspectCompositeNode));
    const preflightProblems = useMemo(() => preflightBlueprint(flowNodes, edges), [flowNodes, edges]);
    const traceEvents = useMemo(() => toTraceEvents(traceQuery.data?.events ?? events), [events, traceQuery.data?.events]);
    const problems = useMemo<StudioProblem[]>(() => [
        ...preflightProblems.map((problem, index) => ({
            id: `preflight.${problem.code}.${problem.nodeId ?? 'graph'}.${problem.fieldPath ?? index}`,
            severity: 'error' as const,
            message: problem.message,
            source: '蓝图预检',
            nodeId: problem.nodeId,
            fieldPath: problem.fieldPath,
        })),
        ...validationProblems,
        ...diagnosticProblems(run?.result, '运行时'),
        ...operationLog
            .filter((entry) => entry.includes('error:'))
            .map((entry, index) => ({ id: `error.${index}.${entry}`, severity: 'error' as const, message: entry, source: 'Studio' })),
    ], [operationLog, preflightProblems, validationProblems, run?.result]);
    const simulationStatus: StudioSimulationStatus | null = simulationQuery.data ? {
        simulationTimeNs: simulationQuery.data.current_time_ns ?? 0,
        processedEvents: simulationQuery.data.processed_events,
        emittedEvents: simulationQuery.data.emitted_events,
        pendingEvents: simulationQuery.data.pending_events,
        inputClosed: run?.lifecycle !== 'running',
    } : null;
    const sessionMutation = useMutation({
        mutationFn: () => authoringQueueRef.current.run(() => createSession(sessionId)),
        onSuccess: (session) => { recordGraphRevision(session.graph_revision); appendLog(`session ready ${session.session_id}`); },
        onError: appendError,
    });
    const loadSampleMutation = useMutation({
        mutationFn: async () => {
            const pluginId = selectedPlugin?.plugin_id ?? selectedPluginId;
            const pluginVersion = selectedPlugin?.plugin_version ?? selectedPluginVersion;
            await loadInstalledSample(sessionId, pluginId, pluginVersion);
            const [graphResponse, inspected] = await Promise.all([getBlueprintDocument(sessionId), inspectPlugin(pluginId, pluginVersion)]);
            return { graphResponse, inspected };
        },
        onSuccess: ({ graphResponse, inspected }) => {
            if (graphResponse.session_id !== sessionId)
                return;
            const nextMetadata = { ...pluginMetadata, [pluginKey(inspected.plugin_id, inspected.plugin_version)]: inspected };
            setPluginMetadata(nextMetadata);
            const converted = graphToReactFlow(graphResponse.graph, { sessionId, pluginMetadata: nextMetadata, nodeTemplates: nodeTemplatesQuery.data?.templates });
            setNodes(converted.nodes);
            setEdges(converted.edges);
            setExecutionModel(graphResponse.graph.execution_model ?? 'dataflow');
            recordGraphRevision(graphResponse.graph_revision);
            selectNode(converted.nodes[0]?.id ?? '');
            setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes, inspected.sample_payload_json, graphResponse.blueprint_document.node_payloads));
            appendLog(`loaded sample graph ${graphResponse.graph.id}`);
        },
        onError: appendError,
    });
    const createTemplateNodeMutation = useMutation({
        mutationFn: ({ templateId, x, y }: {
            templateId: string;
            x: number;
            y: number;
        }) => authoringQueueRef.current.run(async () => {
            const template = nodeTemplatesQuery.data?.templates.find((item) => item.node_template_id === templateId);
            if (!template)
                throw new Error('node template is no longer available');
            if (template.category === 'flow') {
                const mutation = await createFlowNode(sessionId, template.flow_node_kind ?? '', x, y);
                return { mutation, inspected: null, template };
            }
            const inspected = await inspectPlugin(template.plugin_id, template.plugin_version);
            const mutation = await createNodeFromTemplate(sessionId, { plugin_id: template.plugin_id, plugin_version: template.plugin_version, manifest_node_id: template.manifest_node_id, target_asset_id: template.target_asset_id }, x, y);
            return { mutation, inspected, template };
        }),
        onSuccess: ({ mutation, inspected, template }) => {
            if (mutation.session_id !== sessionId)
                return;
            const nextMetadata = inspected
                ? { ...pluginMetadata, [pluginKey(inspected.plugin_id, inspected.plugin_version)]: inspected }
                : pluginMetadata;
            setPluginMetadata(nextMetadata);
            const currentTemplates = nodeTemplatesQuery.data?.templates ?? [];
            const conversionTemplates = currentTemplates.some((item) => item.node_template_id === template.node_template_id)
                ? currentTemplates
                : [...currentTemplates, template];
            const converted = graphToReactFlow(mutation.graph, { sessionId,
                pluginMetadata: nextMetadata,
                nodeTemplates: conversionTemplates,
            });
            setNodes(converted.nodes);
            setEdges(converted.edges);
            recordGraphRevision(mutation.graph_revision);
            setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes, {}, nodePayloadDrafts));
            selectNode(mutation.created_node_id ?? '');
            appendLog(`node created ${template.display_name}`);
        },
        onError: appendError,
    });
    const updateReferenceMutation = useMutation({
        mutationFn: (templateId: string) => authoringQueueRef.current.run(async () => {
            if (!selectedNodeId)
                throw new Error('请选择父级调用点');
            const template = nodeTemplatesQuery.data?.templates.find((item) => item.node_template_id === templateId);
            if (!template)
                throw new Error('目标插件模板已不可用，请刷新插件列表');
            const inspected = await inspectPlugin(template.plugin_id, template.plugin_version);
            const mutation = await updatePluginReference(sessionId, selectedNodeId, { plugin_id: template.plugin_id, plugin_version: template.plugin_version, manifest_node_id: template.manifest_node_id, target_asset_id: template.target_asset_id }, graphRevisionRef.current);
            return { mutation, inspected };
        }),
        onSuccess: ({ mutation, inspected }) => {
            if (mutation.session_id !== sessionId)
                return;
            const nextMetadata = { ...pluginMetadata, [pluginKey(inspected.plugin_id, inspected.plugin_version)]: inspected };
            setPluginMetadata(nextMetadata);
            const converted = graphToReactFlow(mutation.graph, { sessionId,
                pluginMetadata: nextMetadata, nodeTemplates: nodeTemplatesQuery.data?.templates,
                payloadDrafts: nodePayloadDrafts,
            });
            setNodes(converted.nodes);
            setEdges(converted.edges);
            recordGraphRevision(mutation.graph_revision);
            appendLog(`调用引用已更新 ${mutation.updated_node_id}，校验 ${mutation.affected_binding_count ?? 0} 条连线`);
            void projectHistoryQuery.refetch();
        },
        onError: appendError,
    });
    const validateMutation = useMutation({
        mutationFn: () => authoringQueueRef.current.run(async () => {
            return validateGraph(sessionId);
        }),
        onSuccess: (result) => {
            setValidationProblems(diagnosticProblems(result.result, '编译器'));
            appendLog(`validate ${result.ok ? 'ok' : 'failed'}`);
        },
        onError: appendError,
    });
    const runMutation = useMutation({
        mutationFn: () => authoringQueueRef.current.run(async () => {
            const validated = await validateGraph(sessionId);
            setValidationProblems(diagnosticProblems(validated.result, '编译器'));
            if (!validated.ok)
                throw new Error('后端蓝图校验未通过，运行未启动。');
            appendLog('validate ok');
            return startRun(sessionId, `ui-manual-${Date.now()}`, 'OpenOcean Studio manual blueprint');
        }),
        onSuccess: beginRun,
        onError: appendError,
    });
    const debugRunMutation = useMutation({
        mutationFn: () => authoringQueueRef.current.run(async () => {
            const runId = `ui-debug-${Date.now()}`;
            const debugId = `debug.${runId}`;
            const response = await startDebugRun(sessionId, runId, debugId, studioState.breakpoints.filter((item) => item.enabled).map((item) => ({
                breakpoint_id: item.id,
                kind: item.boundary,
                node_id: item.nodeId,
                asset_id: item.assetId ?? '',
            })), studioState.watches.map((item) => ({
                watch_id: item.id,
                kind: 'node_input',
                node_id: item.nodeId ?? '',
                pin_id: item.pinId ?? 'input',
                field_path: item.fieldPath ?? '',
            })));
            return { response, runId, debugId };
        }),
        onSuccess: ({ runId, debugId }) => {
            setDebugSessionId(debugId);
            setActiveRunId(runId);
            setEventSequence(0);
            setEvents([]);
            appendLog(`debug run started ${runId}`);
        },
        onError: appendError,
    });
    const isBusy = installMutation.isPending || uploadMutation.isPending || sessionMutation.isPending
        || loadSampleMutation.isPending || createTemplateNodeMutation.isPending || validateMutation.isPending || runMutation.isPending
        || createProjectMutation.isPending || openProjectMutation.isPending || createAssetMutation.isPending
        || deriveCompositeMutation.isPending || buildCompositeMutation.isPending
        || publishCompositeMutation.isPending || updateReferenceMutation.isPending;
    function selectNode(nodeId: string) {
        dispatch({ type: 'node/select', nodeId });
    }
    async function openProjectAsset(asset: ProjectAssetEntry, preserveCallTrail = false) {
        const isCurrent = navigationRequests.next();
        if (!project)
            return;
        setCompositeView(null);
        setValidationProblems([]);
        try {
            const assetSession = `studio.${asset.asset_id}.${Date.now()}`;
            await createSession(assetSession);
            await bindSessionToAsset(assetSession, project.project_id, asset.asset_id);
            const document = await getBlueprintDocument(assetSession);
            const [metadata, templates, viewState] = await Promise.all([
                loadGraphPluginMetadata(document.graph, pluginMetadata),
                loadNodeTemplatesForActivation(),
                getProjectAssetViewState(project.project_id, asset.asset_id),
            ]);
            if (!isCurrent())
                return;
            setPluginMetadata((known) => ({ ...known, ...metadata }));
            setAssetViewStates((known) => ({ ...known, [asset.asset_id]: viewState }));
            const converted = activateDocument(assetSession, document, metadata, templates);
            dispatch({ type: 'asset/open', asset: {
                    assetId: asset.asset_id,
                    name: asset.display_name,
                    assetType: asset.asset_type,
                    sessionId: assetSession,
                    revision: asset.revision,
                    digest: asset.content_digest,
                } });
            selectNode(converted.nodes.some((node) => node.id === viewState.selected_node_id)
                ? viewState.selected_node_id : converted.nodes[0]?.id ?? '');
            if (!preserveCallTrail)
                setLocalCallTrail([asset]);
            appendLog(`asset opened ${asset.display_name}`);
        }
        catch (error) {
            appendError(error);
        }
    }
    async function openLocalFunction(nodeId: string) {
        const node = nodes.find((candidate) => candidate.id === nodeId);
        const targetAssetId = String((node?.data as Partial<PluginNodeData> | undefined)?.targetAssetId ?? '');
        const target = projectAssetsQuery.data?.assets.find((asset) => asset.asset_id === targetAssetId);
        if (!target || target.asset_type !== 'function_blueprint')
            return;
        const current = projectAssetsQuery.data?.assets.find((asset) => asset.asset_id === studioState.activeAssetId);
        setLocalCallTrail((trail) => {
            const base = trail.length && trail.at(-1)?.asset_id === current?.asset_id
                ? trail : current ? [current] : [];
            return [...base, target];
        });
        await openProjectAsset(target, true);
    }
    async function openCallBreadcrumb(asset: ProjectAssetEntry, index: number) {
        setLocalCallTrail((trail) => trail.slice(0, index + 1));
        await openProjectAsset(asset, true);
    }
    function persistViewport(viewport: Viewport) {
        if (!project || !studioState.activeAssetId || studioState.activeAssetId === 'scratch.local')
            return;
        const assetId = studioState.activeAssetId;
        const current = assetViewStates[assetId] ?? {
            viewport: { x: 0, y: 0, zoom: 1 }, collapsed_groups: [], expanded_nodes: [], selected_node_id: '',
        };
        if (Math.abs(current.viewport.x - viewport.x) < 0.001
            && Math.abs(current.viewport.y - viewport.y) < 0.001
            && Math.abs(current.viewport.zoom - viewport.zoom) < 0.0001
            && current.selected_node_id === studioState.selectedNodeId)
            return;
        const next = { ...current, viewport, selected_node_id: studioState.selectedNodeId };
        setAssetViewStates((known) => ({ ...known, [assetId]: next }));
        window.clearTimeout(viewportSaveTimers.current[assetId]);
        viewportSaveTimers.current[assetId] = window.setTimeout(() => {
            delete viewportSaveTimers.current[assetId];
            void putProjectAssetViewState(project.project_id, assetId, next).catch(appendError);
        }, 150);
    }
    async function navigateToLocation(location: CompositeLocation) {
        const target = projectAssetsQuery.data?.assets.find((asset) => asset.asset_id === location.assetId);
        if (target) {
            await openProjectAsset(target);
            selectNode(location.nodeId ?? '');
            return;
        }
        if (compositeView) {
            setCompositeLocation({ ...location });
            return;
        }
        if ((!location.assetId || location.assetId === studioState.activeAssetId)
            && nodes.some((node) => node.id === location.nodeId)) {
            selectNode(location.nodeId ?? '');
            return;
        }
        appendLog(`error: 无法在当前资产中定位 ${location.assetId}/${location.nodeId ?? ''}。请先打开对应的复合节点。`);
    }
    async function refreshProjectAssetDocument() {
        const isCurrent = navigationRequests.capture();
        if (!project || !sessionId || studioState.activeAssetId === 'scratch.local')
            return;
        const document = await getBlueprintDocument(sessionId);
        const [metadata, templates] = await Promise.all([
            loadGraphPluginMetadata(document.graph, pluginMetadata),
            loadNodeTemplatesForActivation(),
        ]);
        if (!isCurrent())
            return;
        setPluginMetadata((known) => ({ ...known, ...metadata }));
        const converted = graphToReactFlow(document.graph, { sessionId,
            pluginMetadata: metadata, nodeTemplates: templates });
        setNodes(converted.nodes);
        setEdges(converted.edges);
        recordGraphRevision(document.graph_revision);
        setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes, {}, document.blueprint_document.node_payloads));
    }
    function runAll() {
        const isCurrentNavigation = navigationRequests.next();
        void (async () => {
            try {
                const freshSession = `ui.sample.${Date.now()}`;
                setSessionId(freshSession);
                const currentPlugins = await listPlugins();
                let pluginId = selectedPlugin?.plugin_id ?? selectedPluginId;
                let pluginVersion = selectedPlugin?.plugin_version ?? selectedPluginVersion;
                const installedAlready = currentPlugins.packages.some((item) => item.plugin_id === pluginId && item.plugin_version === pluginVersion);
                if (installedAlready)
                    appendLog(`plugin already installed ${pluginId}@${pluginVersion}`);
                else {
                    const installed = await installPlugin(apkgPath);
                    pluginId = installed.plugin_id;
                    pluginVersion = installed.plugin_version;
                    setSelectedPluginId(pluginId);
                    setSelectedPluginVersion(pluginVersion);
                    appendLog(`installed ${pluginId}@${pluginVersion}`);
                    await pluginsQuery.refetch();
                }
                const session = await createSession(freshSession);
                recordGraphRevision(session.graph_revision);
                appendLog(`session ready ${session.session_id}`);
                await loadInstalledSample(freshSession, pluginId, pluginVersion);
                const [graphResponse, inspected] = await Promise.all([getBlueprintDocument(freshSession), inspectPlugin(pluginId, pluginVersion)]);
                const nextMetadata = { ...pluginMetadata, [pluginKey(inspected.plugin_id, inspected.plugin_version)]: inspected };
                setPluginMetadata(nextMetadata);
                if (!isCurrentNavigation())
                    return;
                const templates = await loadNodeTemplatesForActivation();
                const converted = activateDocument(freshSession, graphResponse, nextMetadata, templates);
                selectNode(converted.nodes[0]?.id ?? '');
                appendLog(`loaded sample graph ${graphResponse.graph.id}`);
                const validated = await validateGraph(freshSession);
                appendLog(`validate ${validated.ok ? 'ok' : 'failed'}`);
                if (validated.ok)
                    beginRun(await startRun(freshSession, `ui-manual-${Date.now()}`, `OpenOcean Studio ${pluginId}`));
            }
            catch (error) {
                appendError(error);
            }
        })();
    }
    async function loadNodeTemplatesForActivation() {
        if (nodeTemplatesQuery.data)
            return nodeTemplatesQuery.data.templates;
        const refreshed = await nodeTemplatesQuery.refetch();
        if (!refreshed.data)
            throw new Error('节点模板目录尚未就绪，无法安全打开蓝图。');
        return refreshed.data.templates;
    }
    return (<StudioShell commandBar={<Toolbar onValidate={() => validateMutation.mutate()} onRun={() => runMutation.mutate()} onDebug={() => debugRunMutation.mutate()} onDebugContinue={() => debugActionMutation.mutate('continue')} onStepInto={() => debugActionMutation.mutate('step-into')} onStepOver={() => debugActionMutation.mutate('step-over')} onStepEvent={() => debugActionMutation.mutate('step-event')} onPause={() => pauseMutation.mutate()} onCancel={() => cancelMutation.mutate()} onResume={() => resumeMutation.mutate()} onUndo={() => undoMutation.mutate()} onRedo={() => redoMutation.mutate()} validateDisabled={Boolean(compositeView) || !sessionId || validateMutation.isPending} runDisabled={graphEditDisabled || !sessionId || runMutation.isPending} debugDisabled={!sessionId || debugRunMutation.isPending || graphEditDisabled} debugControlDisabled={debugState !== 'paused' || debugActionMutation.isPending} pauseDisabled={run?.lifecycle !== 'running' || pauseMutation.isPending} cancelDisabled={!run || !ownsRunAdmission(run) || cancelMutation.isPending} resumeDisabled={needsReconciliation(run) || run?.lifecycle !== 'paused' || resumeMutation.isPending} undoDisabled={!project || graphEditDisabled || undoMutation.isPending} redoDisabled={!project || graphEditDisabled || redoMutation.isPending} workspaceLabel={project?.name ?? '临时工作区'}/>} projectExplorer={<ProjectExplorer projectRoot={projectRoot} project={project} assets={projectAssetsQuery.data?.assets ?? []} busy={isBusy || projectAssetsQuery.isLoading} onProjectRootChange={setProjectRoot} onCreateProject={(name) => createProjectMutation.mutate(name)} onOpenProject={() => openProjectMutation.mutate()} onCreateAsset={(name, type) => createAssetMutation.mutate({ name, type })} onOpenAsset={(asset) => void openProjectAsset(asset)} onPublishAsset={(asset) => {
                setCompositeView(null);
                setCompositePublishAsset(asset);
            }} onFunctionContractUpdated={async () => {
                await Promise.all([projectAssetsQuery.refetch(), nodeTemplatesQuery.refetch(), projectHistoryQuery.refetch()]);
                await refreshProjectAssetDocument();
            }}/>} nodeLibrary={<ScratchNodeLibrary apkgPath={apkgPath} sessionId={sessionId} plugins={pluginsQuery.data?.packages ?? []} templates={nodeTemplatesQuery.data?.templates.filter((item) => item.category !== 'compatibility') ?? []} selectedPluginKey={pluginKey(selectedPluginId, selectedPluginVersion)} busy={isBusy || Boolean(compositeView)} graphEditDisabled={graphEditDisabled} executionModel={executionModel} onApkgPathChange={setApkgPath} onSessionIdChange={setSessionId} onPluginSelect={(pluginId, pluginVersion) => { setSelectedPluginId(pluginId); setSelectedPluginVersion(pluginVersion); }} onUpload={(files) => uploadMutation.mutate(files)} onInstall={() => installMutation.mutate()} onCreateSession={() => sessionMutation.mutate()} onLoadSample={() => loadSampleMutation.mutate()} onReload={() => void reloadCurrentDocument()} onTemplateAdd={(templateId) => createTemplateNodeMutation.mutate({ templateId, x: 160, y: 140 })} onValidate={() => validateMutation.mutate()} onRunAll={runAll} onExecutionModelChange={(value) => void changeExecutionModel(value)}/>} editor={<div className="studio-canvas-stack">
          {!compositeView && localCallTrail.length > 0 ? <nav className="local-call-breadcrumbs" aria-label="函数调用路径">
            {localCallTrail.map((asset, index) => <span key={`${asset.asset_id}:${index}`}>
              {index > 0 ? <span aria-hidden="true">/</span> : null}
              <button type="button" disabled={asset.asset_id === studioState.activeAssetId}
                onClick={() => void openCallBreadcrumb(asset, index)}>{asset.display_name}</button>
            </span>)}
            {localCallTrail.length >= 16 ? <strong role="status">调用导航已达 16 层；运行时上限为 64 层</strong> : null}
          </nav> : null}
          {compositeView ? <CompositeExplorer key={`${compositeView.inspection.plugin_id}@${compositeView.inspection.plugin_version}`} initial={compositeView} nodeTypes={nodeTypes} nodeTemplates={nodeTemplatesQuery.data?.templates ?? []} pluginMetadata={pluginMetadata} projectAvailable={Boolean(project)} busy={isBusy} location={compositeLocation} onClose={() => setCompositeView(null)} onDerive={(inspection) => deriveCompositeMutation.mutate(inspection)} onBuild={(inspection, draft) => buildCompositeMutation.mutate({ inspection, draft })}/> : <BlueprintCanvas key={studioState.activeAssetId} nodes={flowNodes} readOnly={graphEditDisabled} edges={edges} nodeTypes={nodeTypes} onNodesChange={onNodesChange} onEdgesChange={onEdgesChange} onNodeSelect={selectNode} onNodeDoubleClick={(nodeId) => void openLocalFunction(nodeId)} onNodeDragStop={(node) => void persistNodePosition(node)} onConnect={(connection) => void connectFields(connection)} onEdgesDelete={(deletedEdges) => void deleteConnections(deletedEdges)} edgeDeletionDisabled={graphEditDisabled} initialViewport={assetViewStates[studioState.activeAssetId]?.viewport} onViewportChange={persistViewport} onTemplateDrop={(templateId, position) => createTemplateNodeMutation.mutate({ templateId, ...position })}/>}
          {compositePublishAsset ? <CompositePublishPanel asset={compositePublishAsset} publicPortCandidates={compositePublicPortCandidates(nodes, compositePublishAsset.asset_id)} busy={isBusy} onClose={() => setCompositePublishAsset(null)} onPublish={(draft) => publishCompositeMutation.mutate(draft)}/> : null}
        </div>} inspector={<>
        {selectedNode && typeof selectedNode.data.pluginId === 'string' ? <PluginReferencePanel key={selectedNode.id} nodeId={selectedNode.id} pluginId={selectedNode.data.pluginId} version={String(selectedNode.data.pluginVersion ?? '')} templates={nodeTemplatesQuery.data?.templates ?? []} connectionCount={edges.filter((edge) => edge.source === selectedNode.id || edge.target === selectedNode.id).length} disabled={graphEditDisabled || updateReferenceMutation.isPending} onUpdate={(templateId) => updateReferenceMutation.mutate(templateId)}/> : null}
        <ScratchInspectorPanel onCommonParameterChange={updateInlineField} contract={contractQuery.data} contractLoading={contractQuery.isLoading} contractError={Boolean(contractQuery.error)} selectedNode={selectedNode} payload={selectedPayloadDraft} connectedHandles={selectedConnectedHandles} graphEditDisabled={graphEditDisabled} compatibleSources={compatibleSources} activeRunId={activeRunId} run={run} resultSummary={resultSummary} onPayloadChange={updateSelectedNodePayload} onPayloadApply={() => void applySelectedNodePayload()} connectionChoices={connectionChoices} onConnectCompatible={(sourceNodeId, choice) => void connectAllCompatibleFields(sourceNodeId, choice)} onInstanceAliasChange={(nodeId, alias) => void updateNodeInstanceAlias(nodeId, alias)} onLoadSnapshot={() => snapshotMutation.mutate()} onLoadReport={() => reportMutation.mutate()}/>
        </>} breakpoints={<BreakpointsPanel breakpoints={studioState.breakpoints} selectedNodeId={selectedNodeId} editable={!debugSessionId || debugState === 'paused'} onAdd={addBreakpoint} onRemove={removeBreakpoint}/>} watch={<WatchPanel watches={studioState.watches} selectedNodeId={selectedNodeId} editable={!debugSessionId || debugState === 'paused'} onAdd={addWatch} onRemove={removeWatch}/>} callStack={<CallStackPanel frames={studioState.callStack} onOpen={(frame) => void navigateToLocation(frameSourceLocation(frame))}/>} problems={<ProblemsPanel problems={problems} onNavigate={(problem) => void navigateToLocation({ assetId: problem.assetId ?? '', nodeId: problem.nodeId, callSite: problem.callSite })}/>} output={<OutputPanel mode={previewMode} snapshot={snapshot} report={report} operationLog={operationLog} resultSummary={resultSummary} onModeChange={setPreviewMode}/>} plot={<PlotPanel key={activeRunId} runId={activeRunId} outputs={resultSummary?.outputs ?? []}/>} history={<HistoryPanel transactions={projectHistoryQuery.data?.transactions ?? []}/>} trace={<TracePanel events={traceEvents} availability={contractQuery.error || traceQuery.error ? 'degraded' : traceQuery.isLoading ? 'loading' : traceEvents.length > 0 ? 'ready' : 'empty'}/>} simulation={<SimulationPanel status={simulationStatus} availability={!activeRunId ? 'empty' : simulationQuery.isLoading ? 'loading' : simulationQuery.error ? 'degraded' : 'ready'}/>}/>);
}
const compositeCandidateHandles = new SocketHandleRegistry();
export function compositePublicPortCandidates(nodes: Node[], assetId: string): CompositePublicPortCandidate[] {
    const candidates: Array<Omit<CompositePublicPortCandidate, 'publicPinId'>> = [];
    for (const node of nodes) {
        const data = node.data as unknown as Partial<PluginNodeData>;
        const isEntry = data.manifestNodeId === 'Language.Entry'
            || data.manifestNodeId === 'Language.EventEntry';
        const isReturn = data.manifestNodeId === 'Language.Return';
        if (!isEntry && !isReturn)
            continue;
        const direction = isEntry ? 'input' : 'output';
        const ports = isEntry ? data.outputs ?? [] : data.inputs ?? [];
        for (const port of ports) {
            if (!port.id || !port.schemaId || !port.typeId)
                continue;
            candidates.push({
                id: compositeCandidateHandles.register(assetId, [direction, node.id, port.id]),
                label: `${direction === 'input' ? '输入' : '输出'} / ${port.label}`,
                direction,
                kind: 'data',
                schemaId: port.schemaId,
                typeId: port.typeId,
                internalAssetId: assetId,
                internalNodeId: node.id,
                internalPinId: port.id,
                path: [],
            });
        }
    }
    const counts = {
        input: candidates.filter((candidate) => candidate.direction === 'input').length,
        output: candidates.filter((candidate) => candidate.direction === 'output').length,
    };
    const indexes = { input: 0, output: 0 };
    return candidates.map((candidate) => {
        const index = indexes[candidate.direction]++;
        return {
            ...candidate,
            publicPinId: counts[candidate.direction] === 1
                ? candidate.direction
                : `${candidate.direction}_${index}`,
        };
    });
}
function isExecHandle(node: Node | undefined, handleId: string | null | undefined, direction: 'input' | 'output'): boolean {
    if (!node || !handleId)
        return false;
    const data = node.data as unknown as Partial<FlowNodeData & PluginNodeData>;
    if (Array.isArray(data.sockets)) {
        return data.sockets.some((socket) => socket.pin_id === handleId &&
            socket.direction === direction &&
            socket.socket_kind === 'exec');
    }
    const sockets = direction === 'input' ? data.execInputs : data.execOutputs;
    return sockets?.some((socket) => socket.pin_id === handleId) ?? false;
}
