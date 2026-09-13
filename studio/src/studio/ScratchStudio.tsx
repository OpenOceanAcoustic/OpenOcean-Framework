import { loadGraphPluginMetadata } from '../blueprint/loadPluginMetadata';
import { useEffect, useMemo, useRef, useState } from 'react';
import { useMutation, useQuery } from '@tanstack/react-query';
import { type Connection, type Edge, type Node, useEdgesState, useNodesState } from '@xyflow/react';
import '@xyflow/react/dist/style.css';

import {
  applyGraphPatch,
  bindSessionToAsset,
  cancelRun,
  buildCompositePackage,
  createProject,
  createProjectAsset,
  createSession,
  deriveCompositePackage,
  createNodeFromTemplate,
  updatePluginReference,
  createFlowNode,
  connectBlueprintSockets,
  connectExecSockets,
  connectCompatibleFields,
  fetchContract,
  getBlueprintDocument,
  getDebugCallStack,
  getDebugStatus,
  getDebugWatchValues,
  getEvents,
  getCompositeDependencyGraph,
  getProjectHistory,
  getReport,
  getRun,
  getSimulationStatus,
  getSnapshot,
  getTraceEvents,
  inspectPlugin,
  inspectCompositePackage,
  installPlugin,
  listPlugins,
  listNodeTemplates,
  listProjectAssets,
  loadInstalledSample,
  pauseRun,
  recommendAdapters,
  removeBlueprintConnection,
  openProject,
  debugAction,
  resumeRun,
  redoProject,
  setDebugBreakpoints,
  setDebugWatches,
  startDebugRun,
  startRun,
  setGraphExecutionModel,
  uploadPlugin,
  updateNodeFieldValue,
  undoProject,
  validateGraph,
  type EventsResponse,
  type CompositeDependencyGraph,
  type CompositePackageInspection,
  type FileContentResponse,
  type PluginInspectResponse,
  type ProjectAssetEntry,
  type ProjectResponse,
  type RunResponse,
} from '../api/client';
import { initialEdges, initialNodes } from '../blueprint/initialGraph';
import {
  normalizeFieldInput,
  parseFieldHandle,
  payloadDraftsForNodes,
  setPathValue,
} from '../blueprint/schemaInterpreter';
import { graphToReactFlow, pluginKey } from '../blueprint/toReactFlow';
import { preflightBlueprint } from './blueprint/preflight';
import { AuthoringQueue } from './authoringQueue';
import { PluginNode, type PluginNodeData, type PortFieldView } from '../components/PluginNode';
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
import {
  CompositePublishPanel,
  type CompositePublicPortCandidate,
  type CompositePublishDraft,
} from './project/CompositePublishPanel';
import { mapRuntimeEventsToNodeStates } from './runtimeStatus';
import { ScratchNodeLibrary } from './scratch/ScratchNodeLibrary';
import {
  enrichNodeData,
  handlesFromEdges,
  parseSnapshotSummary,
  runConsoleMessages,
  shortPath,
  toTraceEvents,
} from './scratch/scratchModel';
import { useStudio } from './StudioContext';
import { StudioShell } from './StudioShell';
import type { StudioProblem, StudioSimulationStatus } from './studioState';

export function ScratchStudio() {
  const { state: studioState, dispatch } = useStudio();
  const [nodes, setNodes, onNodesChange] = useNodesState(initialNodes);
  const [edges, setEdges, onEdgesChange] = useEdgesState(initialEdges);
  const [apkgPath, setApkgPath] = useState('');
  const [sessionId, setSessionId] = useState(`ui.scratch.${Date.now()}`);
  const [graphRevision, setGraphRevision] = useState(0);
  const [executionModel, setExecutionModel] = useState<'dataflow' | 'hybrid_token'>('dataflow');
  const graphRevisionRef = useRef(0);
  const authoringQueueRef = useRef(new AuthoringQueue());
  const [activeRunId, setActiveRunId] = useState('');
  const [eventSequence, setEventSequence] = useState(0);
  const [events, setEvents] = useState<Array<Record<string, unknown>>>([]);
  const [snapshot, setSnapshot] = useState<FileContentResponse | null>(null);
  const [report, setReport] = useState<FileContentResponse | null>(null);
  const [previewMode, setPreviewMode] = useState<'log' | 'snapshot' | 'report'>('log');
  const [autoLoadedRunId, setAutoLoadedRunId] = useState('');
  const [consoleLoadedRunId, setConsoleLoadedRunId] = useState('');
  const [operationLog, setOperationLog] = useState<string[]>([]);
  const [pluginMetadata, setPluginMetadata] = useState<Record<string, PluginInspectResponse>>({});
  const [selectedPluginId, setSelectedPluginId] = useState('');
  const [selectedPluginVersion, setSelectedPluginVersion] = useState('');
  const [nodePayloadDrafts, setNodePayloadDrafts] = useState<Record<string, Record<string, unknown>>>({});
  const [projectRoot, setProjectRoot] = useState('E:/phD_sysu/Framework/OpenOceanProjects/OpenOceanProject');
  const [project, setProject] = useState<ProjectResponse['project'] | null>(null);
  const [debugSessionId, setDebugSessionId] = useState('');
  const [compositeView, setCompositeView] = useState<{
    inspection: CompositePackageInspection;
    dependencyGraph: CompositeDependencyGraph;
  } | null>(null);
  const [compositeLocation, setCompositeLocation] = useState<CompositeLocation>();
  const [validationProblems, setValidationProblems] = useState<StudioProblem[]>([]);
  const [compositePublishAsset, setCompositePublishAsset] = useState<ProjectAssetEntry | null>(null);

  const contractQuery = useQuery({ queryKey: ['contract'], queryFn: ({ signal }) => fetchContract(signal), retry: 1 });
  const pluginsQuery = useQuery({
    queryKey: ['plugins'],
    queryFn: ({ signal }) => listPlugins(signal),
    refetchInterval: 8000,
  });
  const nodeTemplatesQuery = useQuery({
    queryKey: ['blueprint-node-templates', pluginsQuery.data?.packages.length ?? 0],
    queryFn: ({ signal }) => listNodeTemplates(signal),
  });
  const projectAssetsQuery = useQuery({
    queryKey: ['project-assets', project?.project_id],
    queryFn: () => listProjectAssets(project!.project_id),
    enabled: Boolean(project?.project_id),
  });
  const projectHistoryQuery = useQuery({
    queryKey: ['project-history', project?.project_id],
    queryFn: () => getProjectHistory(project!.project_id),
    enabled: Boolean(project?.project_id),
  });
  const runQuery = useQuery({
    queryKey: ['run', activeRunId],
    queryFn: ({ signal }) => getRun(activeRunId, signal),
    enabled: Boolean(activeRunId),
    refetchInterval: (query) => (query.state.data as RunResponse | undefined)?.lifecycle === 'running' ? 1000 : false,
  });
  const eventsQuery = useQuery({
    queryKey: ['events', activeRunId, eventSequence],
    queryFn: ({ signal }) => getEvents(activeRunId, eventSequence, signal),
    enabled: Boolean(activeRunId),
    refetchInterval: activeRunId && runQuery.data?.lifecycle === 'running' ? 1200 : false,
  });
  const simulationQuery = useQuery({
    queryKey: ['simulation', activeRunId],
    queryFn: ({ signal }) => getSimulationStatus(activeRunId, signal),
    enabled: Boolean(activeRunId),
    retry: false,
    refetchInterval: runQuery.data?.lifecycle === 'running' ? 1200 : false,
  });
  const traceQuery = useQuery({
    queryKey: ['trace', activeRunId],
    queryFn: ({ signal }) => getTraceEvents(activeRunId, 0, 500, signal),
    enabled: Boolean(activeRunId) && ['completed', 'failed', 'cancelled'].includes(runQuery.data?.lifecycle ?? ''),
    retry: false,
  });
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
    if (project) return;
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
    if (!project || !studioState.activeAssetId || studioState.activeAssetId === 'scratch.local') return;
    const activeAsset = studioState.openAssets.find((asset) => asset.assetId === studioState.activeAssetId);
    if (!activeAsset || activeAsset.sessionId === sessionId) return;

    let canceled = false;
    void getBlueprintDocument(activeAsset.sessionId)
      .then((document) => {
        if (canceled) return;
        const converted = graphToReactFlow(document.graph_json, { pluginMetadata, nodeTemplates: nodeTemplatesQuery.data?.templates });
        setSessionId(activeAsset.sessionId);
        setNodes(converted.nodes);
        setEdges(converted.edges);
        recordGraphRevision(document.graph_revision);
        setNodePayloadDrafts(payloadDraftsForNodes(
          converted.nodes,
          {},
          document.blueprint_document_json.node_payloads,
        ));
        selectNode(converted.nodes[0]?.id ?? '');
        appendLog(`asset activated ${activeAsset.name}`);
      })
      .catch((error) => {
        if (!canceled) appendError(error);
      });

    return () => {
      canceled = true;
    };
  }, [project, studioState.activeAssetId, studioState.openAssets]);

  useEffect(() => {
    dispatch({ type: 'service/set-health', health: contractQuery.error ? 'degraded' : contractQuery.data ? 'ready' : 'connecting' });
  }, [contractQuery.data, contractQuery.error, dispatch]);

  useEffect(() => {
    const data = eventsQuery.data as EventsResponse | undefined;
    if (!data) return;
    if (data.events.length > 0) setEvents((current) => [...current, ...data.events].slice(-200));
    if (data.next_sequence !== eventSequence) setEventSequence(data.next_sequence);
  }, [eventSequence, eventsQuery.data]);

  useEffect(() => {
    const debug = debugStatusQuery.data?.debug;
    if (!debugSessionId || debug?.state !== 'paused') return;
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

  useEffect(() => {
    if (!activeRunId || consoleLoadedRunId === activeRunId) return;
    if (!['completed', 'failed', 'cancelled', 'canceled'].includes(runQuery.data?.lifecycle ?? '')) return;
    setConsoleLoadedRunId(activeRunId);
    appendLog(`run ${runQuery.data?.lifecycle ?? 'finished'} ${activeRunId}`);
    for (const message of runConsoleMessages(runQuery.data)) appendLog(`console ${message}`);
    if (runQuery.data?.lifecycle === 'failed') {
      setPreviewMode('log');
      dispatch({ type: 'panel/set-bottom', panel: 'output' });
    }
  }, [activeRunId, consoleLoadedRunId, dispatch, runQuery.data]);

  useEffect(() => {
    if (!activeRunId || runQuery.data?.lifecycle !== 'completed' || autoLoadedRunId === activeRunId) return;
    setAutoLoadedRunId(activeRunId);
    void (async () => {
      try {
        const [snapshotContent, reportContent] = await Promise.all([getSnapshot(activeRunId), getReport(activeRunId)]);
        setSnapshot(snapshotContent);
        setReport(reportContent);
        setPreviewMode('log');
        appendLog(`result loaded ${shortPath(snapshotContent.path)}`);
      } catch (error) {
        appendError(error);
      }
    })();
  }, [activeRunId, autoLoadedRunId, runQuery.data?.lifecycle]);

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
    if (!selectedNodeId) return [];
    const ids = [...new Set(edges.filter((edge) => edge.target === selectedNodeId).map((edge) => edge.source))];
    return ids.map((id) => ({ id, label: nodes.find((node) => node.id === id)?.data.label as string || id }));
  }, [edges, nodes, selectedNodeId]);
  const graphEditDisabled = Boolean(compositeView) || run?.lifecycle === 'running' || run?.lifecycle === 'paused';
  const connectedHandlesByNode = useMemo(() => handlesFromEdges(edges), [edges]);
  const selectedConnectedHandles = selectedNodeId
    ? connectedHandlesByNode.get(selectedNodeId) ?? new Set<string>()
    : new Set<string>();
  const runtimeStates = useMemo(() => mapRuntimeEventsToNodeStates(events), [events]);
  const flowNodes = nodes.map((node) => enrichNodeData(
    node,
    nodePayloadDrafts[node.id] ?? {},
    connectedHandlesByNode.get(node.id) ?? new Set<string>(),
    graphEditDisabled,
    runtimeStates,
    updateInlineField,
    deleteNode,
    inspectCompositeNode,
  ));
  const preflightProblems = useMemo(
    () => preflightBlueprint(flowNodes, edges),
    [flowNodes, edges],
  );
  const selectedPlugin = pluginsQuery.data?.packages.find(
    (item) => item.plugin_id === selectedPluginId && item.plugin_version === selectedPluginVersion,
  ) ?? pluginsQuery.data?.packages[0];
  const traceEvents = useMemo(
    () => toTraceEvents(traceQuery.data?.events ?? events),
    [events, traceQuery.data?.events],
  );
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

  useEffect(() => {
    if (!selectedPlugin) return;
    if (selectedPlugin.plugin_id === selectedPluginId && selectedPlugin.plugin_version === selectedPluginVersion) return;
    setSelectedPluginId(selectedPlugin.plugin_id);
    setSelectedPluginVersion(selectedPlugin.plugin_version);
  }, [selectedPlugin, selectedPluginId, selectedPluginVersion]);

  const installMutation = useMutation({
    mutationFn: () => installPlugin(apkgPath),
    onSuccess: async (installed) => {
      appendLog(`installed ${installed.plugin_id}@${installed.plugin_version}`);
      setSelectedPluginId(installed.plugin_id);
      setSelectedPluginVersion(installed.plugin_version);
      await Promise.all([pluginsQuery.refetch(), nodeTemplatesQuery.refetch()]);
    },
    onError: appendError,
  });
  const uploadMutation = useMutation({
    mutationFn: (files: FileList) => uploadPlugin(files),
    onSuccess: async (installed) => {
      appendLog(`uploaded ${installed.plugin_id}@${installed.plugin_version}`);
      setSelectedPluginId(installed.plugin_id);
      setSelectedPluginVersion(installed.plugin_version);
      await Promise.all([pluginsQuery.refetch(), nodeTemplatesQuery.refetch()]);
    },
    onError: appendError,
  });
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
      setNodePayloadDrafts(payloadDraftsForNodes(
        converted.nodes,
        inspected.sample_payload_json,
        graphResponse.blueprint_document_json.node_payloads,
      ));
      appendLog(`loaded sample graph ${graphResponse.graph_json.id}`);
    },
    onError: appendError,
  });
  const createTemplateNodeMutation = useMutation({
    mutationFn: ({ templateId, x, y }: { templateId: string; x: number; y: number }) => authoringQueueRef.current.run(async () => {
      const template = nodeTemplatesQuery.data?.templates.find((item) => item.node_template_id === templateId);
      if (!template) throw new Error('node template is no longer available');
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
      const conversionTemplates = currentTemplates.some((item) =>
        item.node_template_id === template.node_template_id)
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
      if (!selectedNodeId) throw new Error('请选择父级调用点');
      const template = nodeTemplatesQuery.data?.templates.find((item) => item.node_template_id === templateId);
      if (!template) throw new Error('目标插件模板已不可用，请刷新插件列表');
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
      setNodes(converted.nodes); setEdges(converted.edges);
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
      if (!validated.ok) throw new Error('后端蓝图校验未通过，运行未启动。');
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
      const response = await startDebugRun(
        sessionId,
        runId,
        debugId,
        studioState.breakpoints.filter((item) => item.enabled).map((item) => ({
          breakpoint_id: item.id,
          kind: item.boundary,
          node_id: item.nodeId,
          asset_id: item.assetId ?? '',
        })),
        studioState.watches.map((item) => ({
          watch_id: item.id,
          kind: 'node_input',
          node_id: item.nodeId ?? '',
          pin_id: item.pinId ?? 'input',
          field_path: item.fieldPath ?? '',
        })),
      );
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
      if (!debugSessionId) throw new Error('no active debug session');
      return debugAction(debugSessionId, action);
    },
    onSuccess: () => void debugStatusQuery.refetch(),
    onError: appendError,
  });
  const pauseMutation = useMutation({
    mutationFn: () => pauseRun(activeRunId, 'Paused from OpenOcean Studio'),
    onSuccess: (status) => { appendLog(`pause requested ${status.run_id}`); void runQuery.refetch(); },
    onError: appendError,
  });
  const cancelMutation = useMutation({
    mutationFn: () => cancelRun(activeRunId),
    onSuccess: (status) => { appendLog(`cancel requested ${status.run_id}`); void runQuery.refetch(); },
    onError: appendError,
  });
  const resumeMutation = useMutation({
    mutationFn: () => resumeRun(activeRunId, `ui-resume-${Date.now()}`),
    onSuccess: beginRun,
    onError: appendError,
  });
  const snapshotMutation = useMutation({
    mutationFn: () => getSnapshot(activeRunId),
    onSuccess: (content) => { setSnapshot(content); setPreviewMode('snapshot'); appendLog(`snapshot loaded ${shortPath(content.path)}`); },
    onError: appendError,
  });
  const reportMutation = useMutation({
    mutationFn: () => getReport(activeRunId),
    onSuccess: (content) => { setReport(content); setPreviewMode('report'); appendLog(`report loaded ${shortPath(content.path)}`); },
    onError: appendError,
  });
  const createProjectMutation = useMutation({
    mutationFn: (name: string) => createProject(projectRoot, name),
    onSuccess: (response) => {
      setProject(response.project);
      dispatch({ type: 'workspace/set-mode', mode: 'project' });
      appendLog(`project created ${response.project.name}`);
    },
    onError: appendError,
  });
  const openProjectMutation = useMutation({
    mutationFn: () => openProject(projectRoot),
    onSuccess: (response) => {
      setProject(response.project);
      dispatch({ type: 'workspace/set-mode', mode: 'project' });
      appendLog(`project opened ${response.project.name}`);
    },
    onError: appendError,
  });
  const createAssetMutation = useMutation({
    mutationFn: ({ name, type }: { name: string; type: ProjectAssetEntry['asset_type'] }) => {
      if (!project) throw new Error('open a project before creating assets');
      const request: { asset_type: ProjectAssetEntry['asset_type']; display_name: string; language?: Record<string, unknown> } = {
        asset_type: type,
        display_name: name,
      };
      if (type === 'function_blueprint') {
        request.language = {
          callable: { kind: 'procedure', signature_id: `studio.${name}`, version: 1, parameters: [] },
          state_cells: [], interface_methods: [], interface_bindings: [],
        };
      } else if (type === 'blueprint_interface') {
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
      if (!project) throw new Error('open a project before Undo');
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
      if (!project) throw new Error('open a project before Redo');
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
      if (!project) throw new Error('请先创建或打开项目');
      if (!compositeView) throw new Error('没有选中的复合蓝图包');
      return deriveCompositePackage(
        project.project_id,
        inspection.plugin_id,
        inspection.plugin_version,
      );
    },
    onSuccess: async (response) => {
      const rootAssetId = String(response.derivation.root_asset_id ?? '');
      const refreshed = await projectAssetsQuery.refetch();
      await projectHistoryQuery.refetch();
      const rootAsset = refreshed.data?.assets.find((asset) => asset.asset_id === rootAssetId);
      if (!rootAsset) throw new Error(`派生已保存，但项目未返回根资产 ${rootAssetId}，请刷新项目资产。`);
      appendLog(`composite derived ${rootAssetId}`);
      setCompositeView(null);
      await openProjectAsset(rootAsset);
    },
    onError: appendError,
  });
  const buildCompositeMutation = useMutation({
    mutationFn: ({ inspection, draft }: { inspection: CompositePackageInspection; draft: CompositeBuildDraft }) => {
      if (!project) throw new Error('请先创建或打开项目');
      if (!compositeView) throw new Error('没有选中的复合蓝图包');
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
    const currentTemplate = nodeTemplatesQuery.data?.templates.find((item) =>
      item.plugin_id === data?.pluginId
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
    } catch (error) {
      if (data.packageExecutionKind === 'blueprint_program'
        || currentTemplate?.package_execution_kind === 'blueprint_program') {
        appendError(error);
      }
    }
  }

  function addBreakpoint(boundary: 'before_node' | 'after_node' | 'event') {
    if (!selectedNodeId || boundary === 'event') return;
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
    if (!selectedNodeId || !selectedNode) return;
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

  function appendLog(message: string) {
    setOperationLog((current) => [`${new Date().toLocaleTimeString()} ${message}`, ...current].slice(0, 100));
  }

  function appendError(error: unknown) {
    appendLog(error instanceof Error ? `error: ${error.message}` : 'error: unknown failure');
  }

  function recordGraphRevision(revision: number) {
    graphRevisionRef.current = revision;
    setGraphRevision(revision);
  }

  async function changeExecutionModel(value: 'dataflow' | 'hybrid_token') {
    if (graphEditDisabled) return appendLog('execution model update blocked: active run');
    try {
      const document = await authoringQueueRef.current.run(() => setGraphExecutionModel(
        sessionId, value, graphRevisionRef.current,
      ));
      const payloads = document.blueprint_document_json.node_payloads as Record<string, Record<string, unknown>>;
      const converted = graphToReactFlow(document.graph_json, {
        pluginMetadata,
        payloadDrafts: payloads,
        nodeTemplates: nodeTemplatesQuery.data?.templates,
      });
      setNodes(converted.nodes);
      setEdges(converted.edges);
      setNodePayloadDrafts(payloads);
      setExecutionModel(value);
      recordGraphRevision(document.graph_revision);
      appendLog(`execution model ${value}`);
    } catch (error) {
      appendError(error);
    }
  }

  async function applyRevisionedPatch(operations: Array<Record<string, unknown>>) {
    try {
      const result = await applyGraphPatch(sessionId, operations, graphRevisionRef.current);
      recordGraphRevision(result.graph_revision);
      return result;
    } catch (error) {
      const message = error instanceof Error ? error.message : '';
      if (!message.includes('revision conflicts')) throw error;
      const current = await getBlueprintDocument(sessionId);
      recordGraphRevision(current.graph_revision);
      const retried = await applyGraphPatch(sessionId, operations, current.graph_revision);
      recordGraphRevision(retried.graph_revision);
      appendLog(`blueprint revision refreshed ${current.graph_revision}`);
      return retried;
    }
  }

  function beginRun(started: RunResponse) {
    setActiveRunId(started.run_id);
    setEventSequence(0);
    setEvents([]);
    setSnapshot(null);
    setReport(null);
    setPreviewMode('log');
    setAutoLoadedRunId('');
    dispatch({ type: 'panel/set-bottom', panel: 'output' });
    appendLog(`run started ${started.run_id}`);
  }

  function updateSelectedNodePayload(field: PortFieldView, rawValue: unknown) {
    if (!selectedNodeId) return;
    setNodePayloadDrafts((current) => {
      const base = structuredClone(current[selectedNodeId] ?? {});
      setPathValue(base, field.id, normalizeFieldInput(field, rawValue));
      return { ...current, [selectedNodeId]: base };
    });
  }

  async function applySelectedNodePayload() {
    if (!selectedNodeId) return;
    try {
      await applyRevisionedPatch([{ kind: 'set_node_payload_json', node_id: selectedNodeId, payload_json: JSON.stringify(nodePayloadDrafts[selectedNodeId] ?? {}) }]);
      appendLog(`node payload updated ${selectedNodeId}`);
    } catch (error) {
      appendError(error);
    }
  }

  async function persistNodePosition(node: Node) {
    if (graphEditDisabled) return;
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
    } catch (error) {
      appendError(error);
    }
  }

  async function connectFields(connection: Connection) {
    if (graphEditDisabled) return appendLog('field connection blocked: active run');
    const sourceNode = flowNodes.find((node) => node.id === connection.source);
    const targetNode = flowNodes.find((node) => node.id === connection.target);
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
          source_pin_id: connection.sourceHandle,
          target_node_id: connection.target,
          target_pin_id: connection.targetHandle,
        });
        const converted = graphToReactFlow(result.graph_json, { pluginMetadata, nodeTemplates: nodeTemplatesQuery.data?.templates });
        setNodes(converted.nodes);
        setEdges(converted.edges);
        recordGraphRevision(result.graph_revision);
        appendLog(`execution linked ${connection.sourceHandle} -> ${connection.targetHandle}`);
      } catch (error) {
        appendError(error);
        await reloadCurrentDocument();
      }
      return;
    }
    const sourceHandle = parseFieldHandle(connection.sourceHandle);
    const targetHandle = parseFieldHandle(connection.targetHandle);
    if (!connection.source || !connection.target || !sourceHandle || !targetHandle) return appendLog('field connection ignored: missing endpoint');
    try {
      const result = await connectBlueprintSockets(sessionId, {
        source_node_id: connection.source,
        source_pin_id: sourceHandle.pin,
        source_field: sourceHandle.field,
        target_node_id: connection.target,
        target_pin_id: targetHandle.pin,
        target_field: targetHandle.field,
      });
      const converted = graphToReactFlow(result.graph_json, { pluginMetadata, nodeTemplates: nodeTemplatesQuery.data?.templates });
      setNodes(converted.nodes);
      setEdges(converted.edges);
      recordGraphRevision(result.graph_revision);
      appendLog(`field linked ${sourceHandle.field} -> ${targetHandle.field}`);
    } catch (error) {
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
          } else {
            appendLog(`no installed adapter for ${sourceSchema} -> ${targetSchema}`);
          }
        } catch (recommendationError) {
          appendError(recommendationError);
        }
      }
      await reloadCurrentDocument();
    }
  }

  async function connectAllCompatibleFields(sourceNodeId: string) {
    if (!selectedNodeId || graphEditDisabled) return appendLog('compatible connection blocked: active run');
    try {
      const result = await connectCompatibleFields(sessionId, sourceNodeId, selectedNodeId);
      const converted = graphToReactFlow(result.graph_json, { pluginMetadata, nodeTemplates: nodeTemplatesQuery.data?.templates });
      setNodes(converted.nodes);
      setEdges(converted.edges);
      recordGraphRevision(result.graph_revision);
      appendLog(`compatible fields linked ${sourceNodeId} -> ${selectedNodeId} (${result.affected_binding_count ?? 0})`);
    } catch (error) {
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
      const backendEdgeIds = new Set(deletedEdges.map((edge) =>
        typeof edge.data?.backendEdgeId === 'string' ? edge.data.backendEdgeId : edge.id));
      for (const edgeId of backendEdgeIds) {
        mutation = await removeBlueprintConnection(sessionId, edgeId);
      }
      if (!mutation) return;
      const converted = graphToReactFlow(mutation.graph_json, {
        pluginMetadata,
        payloadDrafts: nodePayloadDrafts,
        nodeTemplates: nodeTemplatesQuery.data?.templates,
      });
      setNodes(converted.nodes);
      setEdges(converted.edges);
      recordGraphRevision(mutation.graph_revision);
      appendLog(`connection deleted ${deletedEdges.map((edge) => edge.id).join(', ')}`);
    } catch (error) {
      appendError(error);
      await reloadCurrentDocument();
    }
  }

  async function reloadCurrentDocument() {
    try {
      const document = await getBlueprintDocument(sessionId);
      const payloads = document.blueprint_document_json.node_payloads as Record<string, Record<string, unknown>>;
      const converted = graphToReactFlow(document.graph_json, {
        pluginMetadata,
        payloadDrafts: payloads,
        nodeTemplates: nodeTemplatesQuery.data?.templates,
      });
      setNodes(converted.nodes);
      setEdges(converted.edges);
      setNodePayloadDrafts(payloads);
      setExecutionModel(document.graph_json.execution_model ?? 'dataflow');
      recordGraphRevision(document.graph_revision);
    } catch (error) {
      appendError(error);
    }
  }

  async function updateInlineField(nodeId: string, pinId: string, field: PortFieldView, value: unknown) {
    if (graphEditDisabled) return appendLog('field edit blocked: active run');
    setNodePayloadDrafts((current) => {
      const payload = structuredClone(current[nodeId] ?? {});
      setPathValue(payload, field.id, value);
      return { ...current, [nodeId]: payload };
    });
    try {
      const mutation = await updateNodeFieldValue(sessionId, nodeId, pinId, field.id, value);
      recordGraphRevision(mutation.graph_revision);
      appendLog(`field updated ${nodeId}.${field.id}`);
    } catch (error) {
      appendError(error);
      await reloadCurrentDocument();
    }
  }

  async function deleteNode(nodeId: string) {
    if (graphEditDisabled) return appendLog('node deletion blocked: active run');
    const label = nodes.find((node) => node.id === nodeId)?.data.label;
    if (!window.confirm(`确定删除节点“${String(label ?? nodeId)}”及其全部连线吗？`)) return;
    try {
      await applyRevisionedPatch([{ kind: 'remove_node', node_id: nodeId }]);
      const document = await getBlueprintDocument(sessionId);
      const payloads = document.blueprint_document_json.node_payloads as Record<string, Record<string, unknown>>;
      const converted = graphToReactFlow(document.graph_json, { pluginMetadata, payloadDrafts: payloads, nodeTemplates: nodeTemplatesQuery.data?.templates });
      setNodes(converted.nodes);
      setEdges(converted.edges);
      setNodePayloadDrafts(payloads);
      recordGraphRevision(document.graph_revision);
      if (selectedNodeId === nodeId) selectNode('');
      appendLog(`node deleted ${nodeId}`);
    } catch (error) {
      appendError(error);
    }
  }

  async function updateNodeInstanceAlias(nodeId: string, alias: string) {
    if (graphEditDisabled) return appendLog('node alias update blocked: active run');
    const node = nodes.find((item) => item.id === nodeId);
    if (!node) return appendLog(`error: node not found ${nodeId}`);
    const current = (node.data.authoringMetadata ?? {}) as Record<string, unknown>;
    const currentUi = typeof current.ui === 'object' && current.ui !== null
      ? { ...current.ui as Record<string, unknown> }
      : {};
    const normalized = alias.trim();
    if (normalized) currentUi.instance_alias = normalized;
    else delete currentUi.instance_alias;
    try {
      await applyRevisionedPatch([{
        kind: 'set_node_metadata',
        node_id: nodeId,
        metadata: { ...current, ui: currentUi },
      }]);
      const document = await getBlueprintDocument(sessionId);
      const payloads = document.blueprint_document_json.node_payloads as Record<string, Record<string, unknown>>;
      const converted = graphToReactFlow(document.graph_json, {
        pluginMetadata,
        payloadDrafts: payloads,
        nodeTemplates: nodeTemplatesQuery.data?.templates,
      });
      setNodes(converted.nodes);
      setEdges(converted.edges);
      setNodePayloadDrafts(payloads);
      recordGraphRevision(document.graph_revision);
      selectNode(nodeId);
      appendLog(normalized ? `node alias updated ${nodeId}` : `node alias cleared ${nodeId}`);
    } catch (error) {
      appendError(error);
    }
  }

  async function openProjectAsset(asset: ProjectAssetEntry) {
    if (!project) return;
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
      setNodePayloadDrafts(payloadDraftsForNodes(
        converted.nodes,
        {},
        document.blueprint_document_json.node_payloads,
      ));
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
    } catch (error) {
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
    if (compositeView) { setCompositeLocation({ ...location }); return; }
    if ((!location.assetId || location.assetId === studioState.activeAssetId)
      && nodes.some((node) => node.id === location.nodeId)) {
      selectNode(location.nodeId ?? ''); return;
    }
    appendLog(`error: 无法在当前资产中定位 ${location.assetId}/${location.nodeId ?? ''}。请先打开对应的复合节点。`);
  }

  async function refreshProjectAssetDocument() {
    if (!project || !sessionId || studioState.activeAssetId === 'scratch.local') return;
    const document = await getBlueprintDocument(sessionId);
    const converted = graphToReactFlow(document.graph_json, { pluginMetadata, nodeTemplates: nodeTemplatesQuery.data?.templates });
    setNodes(converted.nodes);
    setEdges(converted.edges);
    recordGraphRevision(document.graph_revision);
    setNodePayloadDrafts(payloadDraftsForNodes(
      converted.nodes,
      {},
      document.blueprint_document_json.node_payloads,
    ));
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
        if (installedAlready) appendLog(`plugin already installed ${pluginId}@${pluginVersion}`);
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
        setNodePayloadDrafts(payloadDraftsForNodes(
          converted.nodes,
          inspected.sample_payload_json,
          graphResponse.blueprint_document_json.node_payloads,
        ));
        appendLog(`loaded sample graph ${graphResponse.graph_json.id}`);
        const validated = await validateGraph(freshSession);
        appendLog(`validate ${validated.ok ? 'ok' : 'failed'}`);
        if (validated.ok) beginRun(await startRun(freshSession, `ui-manual-${Date.now()}`, `OpenOcean Studio ${pluginId}`));
      } catch (error) {
        appendError(error);
      }
    })();
  }

  return (
    <StudioShell
      commandBar={
        <Toolbar
          onValidate={() => validateMutation.mutate()}
          onRun={() => runMutation.mutate()}
          onDebug={() => debugRunMutation.mutate()}
          onDebugContinue={() => debugActionMutation.mutate('continue')}
          onStepInto={() => debugActionMutation.mutate('step-into')}
          onStepOver={() => debugActionMutation.mutate('step-over')}
          onStepEvent={() => debugActionMutation.mutate('step-event')}
          onPause={() => pauseMutation.mutate()}
          onCancel={() => cancelMutation.mutate()}
          onResume={() => resumeMutation.mutate()}
          onUndo={() => undoMutation.mutate()}
          onRedo={() => redoMutation.mutate()}
          validateDisabled={Boolean(compositeView) || !sessionId || validateMutation.isPending}
          runDisabled={Boolean(compositeView) || !sessionId || runMutation.isPending}
          debugDisabled={!sessionId || debugRunMutation.isPending || graphEditDisabled}
          debugControlDisabled={debugState !== 'paused' || debugActionMutation.isPending}
          pauseDisabled={run?.lifecycle !== 'running' || pauseMutation.isPending}
          cancelDisabled={!run || !['running', 'paused'].includes(run.lifecycle) || cancelMutation.isPending}
          resumeDisabled={run?.lifecycle !== 'paused' || resumeMutation.isPending}
          undoDisabled={!project || graphEditDisabled || undoMutation.isPending}
          redoDisabled={!project || graphEditDisabled || redoMutation.isPending}
          workspaceLabel={project?.name ?? '临时工作区'}
        />
      }
      projectExplorer={<ProjectExplorer
        projectRoot={projectRoot}
        project={project}
        assets={projectAssetsQuery.data?.assets ?? []}
        busy={isBusy || projectAssetsQuery.isLoading}
        onProjectRootChange={setProjectRoot}
        onCreateProject={(name) => createProjectMutation.mutate(name)}
        onOpenProject={() => openProjectMutation.mutate()}
        onCreateAsset={(name, type) => createAssetMutation.mutate({ name, type })}
        onOpenAsset={(asset) => void openProjectAsset(asset)}
        onPublishAsset={(asset) => {
          setCompositeView(null);
          setCompositePublishAsset(asset);
        }}
      />}
      nodeLibrary={
        <ScratchNodeLibrary
          apkgPath={apkgPath}
          sessionId={sessionId}
          plugins={pluginsQuery.data?.packages ?? []}
          templates={nodeTemplatesQuery.data?.templates.filter((item) => item.category !== 'compatibility') ?? []}
          selectedPluginKey={`${selectedPluginId}@${selectedPluginVersion}`}
          busy={isBusy || Boolean(compositeView)}
          graphEditDisabled={graphEditDisabled}
          executionModel={executionModel}
          onApkgPathChange={setApkgPath}
          onSessionIdChange={setSessionId}
          onPluginSelect={(pluginId, pluginVersion) => { setSelectedPluginId(pluginId); setSelectedPluginVersion(pluginVersion); }}
          onUpload={(files) => uploadMutation.mutate(files)}
          onInstall={() => installMutation.mutate()}
          onCreateSession={() => sessionMutation.mutate()}
          onLoadSample={() => loadSampleMutation.mutate()}
          onReload={() => void reloadCurrentDocument()}
          onTemplateAdd={(templateId) => createTemplateNodeMutation.mutate({ templateId, x: 160, y: 140 })}
          onValidate={() => validateMutation.mutate()}
          onRunAll={runAll}
          onExecutionModelChange={(value) => void changeExecutionModel(value)}
        />
      }
      editor={
        <div className="studio-canvas-stack">
          {compositeView ? <CompositeExplorer
            key={`${compositeView.inspection.plugin_id}@${compositeView.inspection.plugin_version}`}
            initial={compositeView} nodeTypes={nodeTypes} nodeTemplates={nodeTemplatesQuery.data?.templates ?? []}
            pluginMetadata={pluginMetadata} projectAvailable={Boolean(project)} busy={isBusy}
            location={compositeLocation} onClose={() => setCompositeView(null)}
            onDerive={(inspection) => deriveCompositeMutation.mutate(inspection)}
            onBuild={(inspection, draft) => buildCompositeMutation.mutate({ inspection, draft })}
          /> : <BlueprintCanvas
            nodes={flowNodes}
            readOnly={graphEditDisabled}
            edges={edges}
            nodeTypes={nodeTypes}
            onNodesChange={onNodesChange}
            onEdgesChange={onEdgesChange}
            onNodeSelect={selectNode}
            onNodeDragStop={(node) => void persistNodePosition(node)}
            onConnect={(connection) => void connectFields(connection)}
            onEdgesDelete={(deletedEdges) => void deleteConnections(deletedEdges)}
            edgeDeletionDisabled={graphEditDisabled}
            onTemplateDrop={(templateId, position) => createTemplateNodeMutation.mutate({ templateId, ...position })}
          />}
          {compositePublishAsset ? <CompositePublishPanel
            asset={compositePublishAsset}
            publicPortCandidates={compositePublicPortCandidates(nodes, compositePublishAsset.asset_id)}
            busy={isBusy}
            onClose={() => setCompositePublishAsset(null)}
            onPublish={(draft) => publishCompositeMutation.mutate(draft)}
          /> : null}
        </div>
      }
      inspector={
        <>
        {selectedNode && typeof selectedNode.data.pluginId === 'string' ? <PluginReferencePanel
          key={selectedNode.id}
          nodeId={selectedNode.id} pluginId={selectedNode.data.pluginId}
          version={String(selectedNode.data.pluginVersion ?? '')}
          templates={nodeTemplatesQuery.data?.templates ?? []}
          connectionCount={edges.filter((edge) => edge.source === selectedNode.id || edge.target === selectedNode.id).length}
          disabled={graphEditDisabled || updateReferenceMutation.isPending}
          onUpdate={(templateId) => updateReferenceMutation.mutate(templateId)} /> : null}
        <ScratchInspectorPanel
          contract={contractQuery.data}
          contractLoading={contractQuery.isLoading}
          contractError={Boolean(contractQuery.error)}
          selectedNode={selectedNode}
          payload={selectedPayloadDraft}
          connectedHandles={selectedConnectedHandles}
          graphEditDisabled={graphEditDisabled}
          compatibleSources={compatibleSources}
          activeRunId={activeRunId}
          run={run}
          resultSummary={resultSummary}
          onPayloadChange={updateSelectedNodePayload}
          onPayloadApply={() => void applySelectedNodePayload()}
          onConnectCompatible={(sourceNodeId) => void connectAllCompatibleFields(sourceNodeId)}
          onInstanceAliasChange={(nodeId, alias) => void updateNodeInstanceAlias(nodeId, alias)}
          onLoadSnapshot={() => snapshotMutation.mutate()}
          onLoadReport={() => reportMutation.mutate()}
        />
        </>
      }
      breakpoints={<BreakpointsPanel
        breakpoints={studioState.breakpoints}
        selectedNodeId={selectedNodeId}
        editable={!debugSessionId || debugState === 'paused'}
        onAdd={addBreakpoint}
        onRemove={removeBreakpoint}
      />}
      watch={<WatchPanel
        watches={studioState.watches}
        selectedNodeId={selectedNodeId}
        editable={!debugSessionId || debugState === 'paused'}
        onAdd={addWatch}
        onRemove={removeWatch}
      />}
      callStack={<CallStackPanel frames={studioState.callStack}
        onOpen={(frame) => void navigateToLocation(frameSourceLocation(frame))} />}
      problems={<ProblemsPanel problems={problems}
        onNavigate={(problem) => void navigateToLocation({ assetId: problem.assetId ?? '', nodeId: problem.nodeId, callSite: problem.callSite })} />}
      output={<OutputPanel mode={previewMode} snapshot={snapshot} report={report} operationLog={operationLog} resultSummary={resultSummary} onModeChange={setPreviewMode} />}
      history={<HistoryPanel transactions={projectHistoryQuery.data?.transactions ?? []} />}
      trace={<TracePanel events={traceEvents} availability={contractQuery.error || traceQuery.error ? 'degraded' : traceQuery.isLoading ? 'loading' : traceEvents.length > 0 ? 'ready' : 'empty'} />}
      simulation={<SimulationPanel status={simulationStatus} availability={!activeRunId ? 'empty' : simulationQuery.isLoading ? 'loading' : simulationQuery.error ? 'degraded' : 'ready'} />}
    />
  );
}

export function compositePublicPortCandidates(
  nodes: Node[],
  assetId: string,
): CompositePublicPortCandidate[] {
  const candidates: Array<Omit<CompositePublicPortCandidate, 'publicPinId'>> = [];
  for (const node of nodes) {
    const data = node.data as unknown as Partial<PluginNodeData>;
    const isEntry = data.manifestNodeId === 'Language.Entry'
      || data.manifestNodeId === 'Language.EventEntry';
    const isReturn = data.manifestNodeId === 'Language.Return';
    if (!isEntry && !isReturn) continue;
    const direction = isEntry ? 'input' : 'output';
    const ports = isEntry ? data.outputs ?? [] : data.inputs ?? [];
    for (const port of ports) {
      if (!port.id || !port.schemaId || !port.typeId) continue;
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

function isExecHandle(
  node: Node | undefined,
  handleId: string | null | undefined,
  direction: 'input' | 'output',
): boolean {
  if (!node || !handleId) return false;
  const data = node.data as unknown as Partial<FlowNodeData & PluginNodeData>;
  if (Array.isArray(data.sockets)) {
    return data.sockets.some((socket) =>
      socket.pin_id === handleId &&
      socket.direction === direction &&
      socket.socket_kind === 'exec');
  }
  const sockets = direction === 'input' ? data.execInputs : data.execOutputs;
  return sockets?.some((socket) => socket.pin_id === handleId) ?? false;
}
