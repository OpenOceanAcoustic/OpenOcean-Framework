import { useOperationLog } from './scratch/useOperationLog';
import { usePluginLibrary } from './scratch/usePluginLibrary';
import { useRunObservation } from './scratch/useRunObservation';
import { useProjectWorkspace } from './scratch/useProjectWorkspace';
import { useGraphEditing } from './scratch/useGraphEditing';
import { loadGraphPluginMetadata } from '../blueprint/loadPluginMetadata';
import { useEffect, useMemo, useState } from 'react';
import { useMutation, useQuery } from '@tanstack/react-query';
import { type Node } from '@xyflow/react';
import '@xyflow/react/dist/style.css';
import { bindSessionToAsset, buildCompositePackage, createProjectAsset, createSession, deriveCompositePackage, createNodeFromTemplate, updatePluginReference, createFlowNode, fetchContract, getBlueprintDocument, getDebugCallStack, getDebugStatus, getDebugWatchValues, getCompositeDependencyGraph, inspectPlugin, inspectCompositePackage, installPlugin, listPlugins, loadInstalledSample, debugAction, redoProject, setDebugBreakpoints, setDebugWatches, startDebugRun, startRun, undoProject, validateGraph, type CompositeDependencyGraph, type CompositePackageInspection, type PluginInspectResponse, type ProjectAssetEntry } from '../api/client';
import { payloadDraftsForNodes } from '../blueprint/schemaInterpreter';
import { graphToReactFlow, pluginKey } from '../blueprint/toReactFlow';
import { preflightBlueprint } from './blueprint/preflight';
import { PluginNode, type PluginNodeData } from '../components/PluginNode';
import { FlowNode, type FlowNodeData } from '../components/FlowNode';
import { SinkNode, type SinkNodeData } from '../components/SinkNode';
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
import { ProjectExplorer } from './project/ProjectExplorer';
import type { CompositeBuildDraft } from './project/CompositePackagePanel';
import { CompositeExplorer, type CompositeLocation } from './project/CompositeExplorer';
import { PluginReferencePanel } from './project/PluginReferencePanel';
import { diagnosticProblems, frameSourceLocation } from './diagnosticNavigation';
import { CompositePublishPanel, type CompositePublicPortCandidate, type CompositePublishDraft } from './project/CompositePublishPanel';
import { mapRuntimeEventsToNodeStates } from './runtimeStatus';
import { ScratchNodeLibrary } from './scratch/ScratchNodeLibrary';
import { enrichNodeData, handlesFromEdges, parseSnapshotSummary, toTraceEvents } from './scratch/scratchModel';
import { useStudio } from './StudioContext';
import { StudioShell } from './StudioShell';
import type { StudioProblem, StudioSimulationStatus } from './studioState';
export function ScratchStudio() {
    const { state: studioState, dispatch } = useStudio();
    const [pluginMetadata, setPluginMetadata] = useState<Record<string, PluginInspectResponse>>({});
    const [debugSessionId, setDebugSessionId] = useState('');
    const [compositeView, setCompositeView] = useState<{
        inspection: CompositePackageInspection;
        dependencyGraph: CompositeDependencyGraph;
    } | null>(null);
    const [compositeLocation, setCompositeLocation] = useState<CompositeLocation>();
    const [validationProblems, setValidationProblems] = useState<StudioProblem[]>([]);
    const [compositePublishAsset, setCompositePublishAsset] = useState<ProjectAssetEntry | null>(null);
    const { operationLog, setOperationLog, appendLog, appendError } = useOperationLog({});
    const { apkgPath, setApkgPath, selectedPluginId, setSelectedPluginId, selectedPluginVersion, setSelectedPluginVersion, pluginsQuery, nodeTemplatesQuery, selectedPlugin, installMutation, uploadMutation } = usePluginLibrary({ appendLog, appendError });
    const { activeRunId, setActiveRunId, eventSequence, setEventSequence, events, setEvents, snapshot, setSnapshot, report, setReport, previewMode, setPreviewMode, autoLoadedRunId, setAutoLoadedRunId, consoleLoadedRunId, setConsoleLoadedRunId, runQuery, eventsQuery, simulationQuery, traceQuery, pauseMutation, cancelMutation, resumeMutation, snapshotMutation, reportMutation, beginRun } = useRunObservation({ appendLog, dispatch, appendError });
    const { projectRoot, setProjectRoot, project, setProject, projectAssetsQuery, projectHistoryQuery, createProjectMutation, openProjectMutation } = useProjectWorkspace({ dispatch, appendLog, appendError });
    const { nodes, setNodes, onNodesChange, edges, setEdges, onEdgesChange, sessionId, setSessionId, graphRevision, setGraphRevision, executionModel, setExecutionModel, graphRevisionRef, authoringQueueRef, nodePayloadDrafts, setNodePayloadDrafts, recordGraphRevision, changeExecutionModel, applyRevisionedPatch, updateSelectedNodePayload, applySelectedNodePayload, persistNodePosition, connectFields, connectAllCompatibleFields, deleteConnections, reloadCurrentDocument, updateInlineField, deleteNode, updateNodeInstanceAlias } = useGraphEditing({ pluginMetadata, graphEditDisabled: Boolean(compositeView) || runQuery.data?.lifecycle === 'running' || runQuery.data?.lifecycle === 'paused', appendLog, nodeTemplatesQuery, appendError, selectedNodeId: studioState.selectedNodeId, selectNode });
    const contractQuery = useQuery({ queryKey: ['contract'], queryFn: ({ signal }) => fetchContract(signal), retry: 1 });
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
        if (!project || !studioState.activeAssetId || studioState.activeAssetId === 'scratch.local')
            return;
        const activeAsset = studioState.openAssets.find((asset) => asset.assetId === studioState.activeAssetId);
        if (!activeAsset || activeAsset.sessionId === sessionId)
            return;
        let canceled = false;
        void getBlueprintDocument(activeAsset.sessionId)
            .then((document) => {
            if (canceled)
                return;
            const converted = graphToReactFlow(document.graph_json, { pluginMetadata, nodeTemplates: nodeTemplatesQuery.data?.templates });
            setSessionId(activeAsset.sessionId);
            setNodes(converted.nodes);
            setEdges(converted.edges);
            recordGraphRevision(document.graph_revision);
            setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes, {}, document.blueprint_document_json.node_payloads));
            selectNode(converted.nodes[0]?.id ?? '');
            appendLog(`asset activated ${activeAsset.name}`);
        })
            .catch((error) => {
            if (!canceled)
                appendError(error);
        });
        return () => {
            canceled = true;
        };
    }, [project, studioState.activeAssetId, studioState.openAssets]);
    useEffect(() => {
        dispatch({ type: 'service/set-health', health: contractQuery.error ? 'degraded' : contractQuery.data ? 'ready' : 'connecting' });
    }, [contractQuery.data, contractQuery.error, dispatch]);
    useEffect(() => {
        const debug = debugStatusQuery.data?.debug;
        if (!debugSessionId || debug?.state !== 'paused')
            return;
        void Promise.all([getDebugCallStack(debugSessionId), getDebugWatchValues(debugSessionId)])
            .then(([stack, watches]) => {
            const frames = Array.isArray(stack.debug.frames) ? stack.debug.frames : [];
            dispatch({ type: 'call-stack/set', frames: frames.map((value, index) => {
                    const frame = value as Record<string, unknown>;
                    return {
                        id: String(frame.frame_id ?? index),
                        assetId: String(frame.asset_id ?? ''),
                        callableName: String(frame.asset_id ?? 'Blueprint callable'),
                        nodeId: String(frame.current_node_id ?? ''),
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
            .catch(appendError);
    }, [debugSessionId, debugStatusQuery.data?.debug, dispatch]);
    const nodeTypes = useMemo(() => ({
        pluginNode: PluginNode,
        flowNode: FlowNode,
        valueControlNode: ValueControlNode,
        sinkNode: SinkNode,
    }), []);
    const run = runQuery.data;
    const debugState = String(debugStatusQuery.data?.debug.state ?? '');
    const resultSummary = useMemo(() => parseSnapshotSummary(snapshot?.content), [snapshot]);
    const selectedNodeId = studioState.selectedNodeId;
    const selectedNode = nodes.find((node) => node.id === selectedNodeId);
    const selectedPayloadDraft = selectedNodeId ? nodePayloadDrafts[selectedNodeId] ?? {} : {};
    const compatibleSources = useMemo(() => {
        if (!selectedNodeId)
            return [];
        const ids = [...new Set(edges.filter((edge) => edge.target === selectedNodeId).map((edge) => edge.source))];
        return ids.map((id) => ({ id, label: nodes.find((node) => node.id === id)?.data.label as string || id }));
    }, [edges, nodes, selectedNodeId]);
    const graphEditDisabled = Boolean(compositeView) || run?.lifecycle === 'running' || run?.lifecycle === 'paused';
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
            const nextMetadata = { ...pluginMetadata, [pluginKey(inspected.plugin_id, inspected.plugin_version)]: inspected };
            setPluginMetadata(nextMetadata);
            const converted = graphToReactFlow(graphResponse.graph_json, { pluginMetadata: nextMetadata, nodeTemplates: nodeTemplatesQuery.data?.templates });
            setNodes(converted.nodes);
            setEdges(converted.edges);
            setExecutionModel(graphResponse.graph_json.execution_model ?? 'dataflow');
            recordGraphRevision(graphResponse.graph_revision);
            selectNode(converted.nodes[0]?.id ?? '');
            setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes, inspected.sample_payload_json, graphResponse.blueprint_document_json.node_payloads));
            appendLog(`loaded sample graph ${graphResponse.graph_json.id}`);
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
            const mutation = await createNodeFromTemplate(sessionId, templateId, x, y);
            return { mutation, inspected, template };
        }),
        onSuccess: ({ mutation, inspected, template }) => {
            const nextMetadata = inspected
                ? { ...pluginMetadata, [pluginKey(inspected.plugin_id, inspected.plugin_version)]: inspected }
                : pluginMetadata;
            setPluginMetadata(nextMetadata);
            const currentTemplates = nodeTemplatesQuery.data?.templates ?? [];
            const conversionTemplates = currentTemplates.some((item) => item.node_template_id === template.node_template_id)
                ? currentTemplates
                : [...currentTemplates, template];
            const converted = graphToReactFlow(mutation.graph_json, {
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
            const mutation = await updatePluginReference(sessionId, selectedNodeId, templateId, graphRevisionRef.current);
            return { mutation, inspected };
        }),
        onSuccess: ({ mutation, inspected }) => {
            const nextMetadata = { ...pluginMetadata, [pluginKey(inspected.plugin_id, inspected.plugin_version)]: inspected };
            setPluginMetadata(nextMetadata);
            const converted = graphToReactFlow(mutation.graph_json, {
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
    const debugActionMutation = useMutation({
        mutationFn: (action: 'continue' | 'step-into' | 'step-over' | 'step-event') => {
            if (!debugSessionId)
                throw new Error('no active debug session');
            return debugAction(debugSessionId, action);
        },
        onSuccess: () => void debugStatusQuery.refetch(),
        onError: appendError,
    });
    const createAssetMutation = useMutation({
        mutationFn: ({ name, type }: {
            name: string;
            type: ProjectAssetEntry['asset_type'];
        }) => {
            if (!project)
                throw new Error('open a project before creating assets');
            const request: {
                asset_type: ProjectAssetEntry['asset_type'];
                display_name: string;
                language?: Record<string, unknown>;
            } = {
                asset_type: type,
                display_name: name,
            };
            if (type === 'function_blueprint') {
                request.language = {
                    callable: { kind: 'procedure', signature_id: `studio.${name}`, version: 1, parameters: [] },
                    state_cells: [], interface_methods: [], interface_bindings: [],
                };
            }
            else if (type === 'blueprint_interface') {
                request.language = {
                    callable: { kind: 'none', signature_id: '', version: 1, parameters: [] },
                    state_cells: [], interface_bindings: [],
                    interface_methods: [{
                            method_id: 'execute', kind: 'function',
                            signature: { kind: 'procedure', signature_id: `studio.${name}.execute`, version: 1, parameters: [] },
                        }],
                };
            }
            return createProjectAsset(project.project_id, request);
        },
        onSuccess: async () => {
            appendLog('project asset created');
            await Promise.all([projectAssetsQuery.refetch(), projectHistoryQuery.refetch()]);
        },
        onError: appendError,
    });
    const undoMutation = useMutation({
        mutationFn: () => {
            if (!project)
                throw new Error('open a project before Undo');
            return undoProject(project.project_id);
        },
        onSuccess: async () => {
            await refreshProjectAssetDocument();
            await Promise.all([projectAssetsQuery.refetch(), projectHistoryQuery.refetch()]);
            appendLog('project transaction undone');
        },
        onError: appendError,
    });
    const redoMutation = useMutation({
        mutationFn: () => {
            if (!project)
                throw new Error('open a project before Redo');
            return redoProject(project.project_id);
        },
        onSuccess: async () => {
            await refreshProjectAssetDocument();
            await Promise.all([projectAssetsQuery.refetch(), projectHistoryQuery.refetch()]);
            appendLog('project transaction redone');
        },
        onError: appendError,
    });
    const deriveCompositeMutation = useMutation({
        mutationFn: (inspection: CompositePackageInspection) => {
            if (!project)
                throw new Error('请先创建或打开项目');
            if (!compositeView)
                throw new Error('没有选中的复合蓝图包');
            return deriveCompositePackage(project.project_id, inspection.plugin_id, inspection.plugin_version);
        },
        onSuccess: async (response) => {
            const rootAssetId = String(response.derivation.root_asset_id ?? '');
            const refreshed = await projectAssetsQuery.refetch();
            await projectHistoryQuery.refetch();
            const rootAsset = refreshed.data?.assets.find((asset) => asset.asset_id === rootAssetId);
            if (!rootAsset)
                throw new Error(`派生已保存，但项目未返回根资产 ${rootAssetId}，请刷新项目资产。`);
            appendLog(`composite derived ${rootAssetId}`);
            setCompositeView(null);
            await openProjectAsset(rootAsset);
        },
        onError: appendError,
    });
    const buildCompositeMutation = useMutation({
        mutationFn: ({ inspection, draft }: {
            inspection: CompositePackageInspection;
            draft: CompositeBuildDraft;
        }) => {
            if (!project)
                throw new Error('请先创建或打开项目');
            if (!compositeView)
                throw new Error('没有选中的复合蓝图包');
            return buildCompositePackage(project.project_id, {
                source_plugin_id: inspection.plugin_id,
                source_plugin_version: inspection.plugin_version,
                plugin_id: draft.pluginId,
                plugin_version: draft.pluginVersion,
                display_name: draft.displayName,
                output_path: draft.outputPath,
                bundle_dependencies: draft.bundleDependencies,
            });
        },
        onSuccess: (response) => {
            appendLog(`composite built ${String(response.build.package_path ?? '')}`);
        },
        onError: appendError,
    });
    const publishCompositeMutation = useMutation({
        mutationFn: (draft: CompositePublishDraft) => {
            if (!project || !compositePublishAsset) {
                throw new Error('请选择项目中的工作流或函数资产');
            }
            return buildCompositePackage(project.project_id, {
                project_root_asset_id: compositePublishAsset.asset_id,
                plugin_id: draft.pluginId,
                plugin_version: draft.pluginVersion,
                display_name: draft.displayName,
                output_path: draft.outputPath,
                bundle_dependencies: draft.bundleDependencies,
                public_bindings: draft.publicBindings,
            });
        },
        onSuccess: (response) => {
            appendLog(`composite published ${String(response.build.package_path ?? '')}`);
            setCompositePublishAsset(null);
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
    async function inspectCompositeNode(nodeId: string) {
        const node = nodes.find((item) => item.id === nodeId);
        const data = node?.data as unknown as Partial<PluginNodeData> | undefined;
        const currentTemplate = nodeTemplatesQuery.data?.templates.find((item) => item.plugin_id === data?.pluginId
            && item.plugin_version === data?.pluginVersion
            && item.manifest_node_id === data?.manifestNodeId);
        if (!data?.pluginId || !data.pluginVersion) {
            return;
        }
        try {
            const [inspection, dependencyGraph] = await Promise.all([
                inspectCompositePackage(data.pluginId, data.pluginVersion),
                getCompositeDependencyGraph(data.pluginId, data.pluginVersion),
            ]);
            setCompositeLocation(undefined);
            setCompositeView({
                inspection: inspection.inspection,
                dependencyGraph: dependencyGraph.dependency_graph,
            });
            setCompositePublishAsset(null);
            appendLog(`composite opened ${data.pluginId}@${data.pluginVersion}`);
        }
        catch (error) {
            if (data.packageExecutionKind === 'blueprint_program'
                || currentTemplate?.package_execution_kind === 'blueprint_program') {
                appendError(error);
            }
        }
    }
    function addBreakpoint(boundary: 'before_node' | 'after_node' | 'event') {
        if (!selectedNodeId || boundary === 'event')
            return;
        const breakpoint = {
            id: `${boundary}.${selectedNodeId}`,
            nodeId: selectedNodeId,
            boundary,
            enabled: true,
            assetId: studioState.activeAssetId === 'scratch.local' ? undefined : studioState.activeAssetId,
        } as const;
        const next = [...studioState.breakpoints.filter((item) => item.id !== breakpoint.id), breakpoint];
        dispatch({ type: 'breakpoint/add', breakpoint });
        if (debugSessionId && debugStatusQuery.data?.debug.state === 'paused') {
            void setDebugBreakpoints(debugSessionId, next.map((item) => ({
                breakpoint_id: item.id, kind: item.boundary, node_id: item.nodeId, asset_id: item.assetId ?? '',
            }))).catch(appendError);
        }
    }
    function removeBreakpoint(id: string) {
        const next = studioState.breakpoints.filter((item) => item.id !== id);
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
        const next = [...studioState.watches.filter((item) => item.id !== watch.id), watch];
        dispatch({ type: 'watch/add', watch });
        if (debugSessionId && debugStatusQuery.data?.debug.state === 'paused') {
            void setDebugWatches(debugSessionId, next.map((item) => ({
                watch_id: item.id, kind: 'node_input', node_id: item.nodeId ?? '',
                pin_id: item.pinId ?? '', field_path: item.fieldPath ?? '',
            }))).catch(appendError);
        }
    }
    function removeWatch(id: string) {
        const next = studioState.watches.filter((item) => item.id !== id);
        dispatch({ type: 'watch/remove', watchId: id });
        if (debugSessionId && debugStatusQuery.data?.debug.state === 'paused') {
            void setDebugWatches(debugSessionId, next.map((item) => ({
                watch_id: item.id, kind: 'node_input', node_id: item.nodeId ?? '',
                pin_id: item.pinId ?? '', field_path: item.fieldPath ?? '',
            }))).catch(appendError);
        }
    }
    async function openProjectAsset(asset: ProjectAssetEntry) {
        if (!project)
            return;
        setCompositeView(null);
        setValidationProblems([]);
        try {
            const assetSession = `studio.${asset.asset_id}.${Date.now()}`;
            await createSession(assetSession);
            await bindSessionToAsset(assetSession, project.project_id, asset.asset_id);
            const document = await getBlueprintDocument(assetSession);
            const metadata = await loadGraphPluginMetadata(document.graph_json, pluginMetadata);
            setPluginMetadata((known) => ({ ...known, ...metadata }));
            const converted = graphToReactFlow(document.graph_json, {
                pluginMetadata: metadata, nodeTemplates: nodeTemplatesQuery.data?.templates,
                payloadDrafts: document.blueprint_document_json.node_payloads as Record<string, Record<string, unknown>>,
            });
            setSessionId(assetSession);
            setNodes(converted.nodes);
            setEdges(converted.edges);
            recordGraphRevision(document.graph_revision);
            setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes, {}, document.blueprint_document_json.node_payloads));
            dispatch({ type: 'asset/open', asset: {
                    assetId: asset.asset_id,
                    name: asset.display_name,
                    assetType: asset.asset_type,
                    sessionId: assetSession,
                    revision: asset.revision,
                    digest: asset.content_digest,
                } });
            selectNode(converted.nodes[0]?.id ?? '');
            appendLog(`asset opened ${asset.display_name}`);
        }
        catch (error) {
            appendError(error);
        }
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
        if (!project || !sessionId || studioState.activeAssetId === 'scratch.local')
            return;
        const document = await getBlueprintDocument(sessionId);
        const converted = graphToReactFlow(document.graph_json, { pluginMetadata, nodeTemplates: nodeTemplatesQuery.data?.templates });
        setNodes(converted.nodes);
        setEdges(converted.edges);
        recordGraphRevision(document.graph_revision);
        setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes, {}, document.blueprint_document_json.node_payloads));
    }
    function runAll() {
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
                const converted = graphToReactFlow(graphResponse.graph_json, { pluginMetadata: nextMetadata, nodeTemplates: nodeTemplatesQuery.data?.templates });
                setNodes(converted.nodes);
                setEdges(converted.edges);
                recordGraphRevision(graphResponse.graph_revision);
                selectNode(converted.nodes[0]?.id ?? '');
                setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes, inspected.sample_payload_json, graphResponse.blueprint_document_json.node_payloads));
                appendLog(`loaded sample graph ${graphResponse.graph_json.id}`);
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
    return (<StudioShell commandBar={<Toolbar onValidate={() => validateMutation.mutate()} onRun={() => runMutation.mutate()} onDebug={() => debugRunMutation.mutate()} onDebugContinue={() => debugActionMutation.mutate('continue')} onStepInto={() => debugActionMutation.mutate('step-into')} onStepOver={() => debugActionMutation.mutate('step-over')} onStepEvent={() => debugActionMutation.mutate('step-event')} onPause={() => pauseMutation.mutate()} onCancel={() => cancelMutation.mutate()} onResume={() => resumeMutation.mutate()} onUndo={() => undoMutation.mutate()} onRedo={() => redoMutation.mutate()} validateDisabled={Boolean(compositeView) || !sessionId || validateMutation.isPending} runDisabled={Boolean(compositeView) || !sessionId || runMutation.isPending} debugDisabled={!sessionId || debugRunMutation.isPending || graphEditDisabled} debugControlDisabled={debugState !== 'paused' || debugActionMutation.isPending} pauseDisabled={run?.lifecycle !== 'running' || pauseMutation.isPending} cancelDisabled={!run || !['running', 'paused'].includes(run.lifecycle) || cancelMutation.isPending} resumeDisabled={run?.lifecycle !== 'paused' || resumeMutation.isPending} undoDisabled={!project || graphEditDisabled || undoMutation.isPending} redoDisabled={!project || graphEditDisabled || redoMutation.isPending} workspaceLabel={project?.name ?? '临时工作区'}/>} projectExplorer={<ProjectExplorer projectRoot={projectRoot} project={project} assets={projectAssetsQuery.data?.assets ?? []} busy={isBusy || projectAssetsQuery.isLoading} onProjectRootChange={setProjectRoot} onCreateProject={(name) => createProjectMutation.mutate(name)} onOpenProject={() => openProjectMutation.mutate()} onCreateAsset={(name, type) => createAssetMutation.mutate({ name, type })} onOpenAsset={(asset) => void openProjectAsset(asset)} onPublishAsset={(asset) => {
                setCompositeView(null);
                setCompositePublishAsset(asset);
            }}/>} nodeLibrary={<ScratchNodeLibrary apkgPath={apkgPath} sessionId={sessionId} plugins={pluginsQuery.data?.packages ?? []} templates={nodeTemplatesQuery.data?.templates.filter((item) => item.category !== 'compatibility') ?? []} selectedPluginKey={`${selectedPluginId}@${selectedPluginVersion}`} busy={isBusy || Boolean(compositeView)} graphEditDisabled={graphEditDisabled} executionModel={executionModel} onApkgPathChange={setApkgPath} onSessionIdChange={setSessionId} onPluginSelect={(pluginId, pluginVersion) => { setSelectedPluginId(pluginId); setSelectedPluginVersion(pluginVersion); }} onUpload={(files) => uploadMutation.mutate(files)} onInstall={() => installMutation.mutate()} onCreateSession={() => sessionMutation.mutate()} onLoadSample={() => loadSampleMutation.mutate()} onReload={() => void reloadCurrentDocument()} onTemplateAdd={(templateId) => createTemplateNodeMutation.mutate({ templateId, x: 160, y: 140 })} onValidate={() => validateMutation.mutate()} onRunAll={runAll} onExecutionModelChange={(value) => void changeExecutionModel(value)}/>} editor={<div className="studio-canvas-stack">
          {compositeView ? <CompositeExplorer key={`${compositeView.inspection.plugin_id}@${compositeView.inspection.plugin_version}`} initial={compositeView} nodeTypes={nodeTypes} nodeTemplates={nodeTemplatesQuery.data?.templates ?? []} pluginMetadata={pluginMetadata} projectAvailable={Boolean(project)} busy={isBusy} location={compositeLocation} onClose={() => setCompositeView(null)} onDerive={(inspection) => deriveCompositeMutation.mutate(inspection)} onBuild={(inspection, draft) => buildCompositeMutation.mutate({ inspection, draft })}/> : <BlueprintCanvas nodes={flowNodes} readOnly={graphEditDisabled} edges={edges} nodeTypes={nodeTypes} onNodesChange={onNodesChange} onEdgesChange={onEdgesChange} onNodeSelect={selectNode} onNodeDragStop={(node) => void persistNodePosition(node)} onConnect={(connection) => void connectFields(connection)} onEdgesDelete={(deletedEdges) => void deleteConnections(deletedEdges)} edgeDeletionDisabled={graphEditDisabled} onTemplateDrop={(templateId, position) => createTemplateNodeMutation.mutate({ templateId, ...position })}/>}
          {compositePublishAsset ? <CompositePublishPanel asset={compositePublishAsset} publicPortCandidates={compositePublicPortCandidates(nodes, compositePublishAsset.asset_id)} busy={isBusy} onClose={() => setCompositePublishAsset(null)} onPublish={(draft) => publishCompositeMutation.mutate(draft)}/> : null}
        </div>} inspector={<>
        {selectedNode && typeof selectedNode.data.pluginId === 'string' ? <PluginReferencePanel key={selectedNode.id} nodeId={selectedNode.id} pluginId={selectedNode.data.pluginId} version={String(selectedNode.data.pluginVersion ?? '')} templates={nodeTemplatesQuery.data?.templates ?? []} connectionCount={edges.filter((edge) => edge.source === selectedNode.id || edge.target === selectedNode.id).length} disabled={graphEditDisabled || updateReferenceMutation.isPending} onUpdate={(templateId) => updateReferenceMutation.mutate(templateId)}/> : null}
        <ScratchInspectorPanel contract={contractQuery.data} contractLoading={contractQuery.isLoading} contractError={Boolean(contractQuery.error)} selectedNode={selectedNode} payload={selectedPayloadDraft} connectedHandles={selectedConnectedHandles} graphEditDisabled={graphEditDisabled} compatibleSources={compatibleSources} activeRunId={activeRunId} run={run} resultSummary={resultSummary} onPayloadChange={updateSelectedNodePayload} onPayloadApply={() => void applySelectedNodePayload()} onConnectCompatible={(sourceNodeId) => void connectAllCompatibleFields(sourceNodeId)} onInstanceAliasChange={(nodeId, alias) => void updateNodeInstanceAlias(nodeId, alias)} onLoadSnapshot={() => snapshotMutation.mutate()} onLoadReport={() => reportMutation.mutate()}/>
        </>} breakpoints={<BreakpointsPanel breakpoints={studioState.breakpoints} selectedNodeId={selectedNodeId} editable={!debugSessionId || debugState === 'paused'} onAdd={addBreakpoint} onRemove={removeBreakpoint}/>} watch={<WatchPanel watches={studioState.watches} selectedNodeId={selectedNodeId} editable={!debugSessionId || debugState === 'paused'} onAdd={addWatch} onRemove={removeWatch}/>} callStack={<CallStackPanel frames={studioState.callStack} onOpen={(frame) => void navigateToLocation(frameSourceLocation(frame))}/>} problems={<ProblemsPanel problems={problems} onNavigate={(problem) => void navigateToLocation({ assetId: problem.assetId ?? '', nodeId: problem.nodeId, callSite: problem.callSite })}/>} output={<OutputPanel mode={previewMode} snapshot={snapshot} report={report} operationLog={operationLog} resultSummary={resultSummary} onModeChange={setPreviewMode}/>} history={<HistoryPanel transactions={projectHistoryQuery.data?.transactions ?? []}/>} trace={<TracePanel events={traceEvents} availability={contractQuery.error || traceQuery.error ? 'degraded' : traceQuery.isLoading ? 'loading' : traceEvents.length > 0 ? 'ready' : 'empty'}/>} simulation={<SimulationPanel status={simulationStatus} availability={!activeRunId ? 'empty' : simulationQuery.isLoading ? 'loading' : simulationQuery.error ? 'degraded' : 'ready'}/>}/>);
}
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
                id: `${direction}:${node.id}:${port.id}`,
                label: `${direction === 'input' ? '输入' : '输出'} / ${port.label}`,
                direction,
                kind: 'data',
                schemaId: port.schemaId,
                typeId: port.typeId,
                internalAssetId: assetId,
                internalNodeId: node.id,
                internalPinId: port.id,
                fieldPath: '',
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
