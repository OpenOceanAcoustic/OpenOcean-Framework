import { useEffect, useMemo, useState } from 'react';
import { useMutation, useQuery } from '@tanstack/react-query';
import { addEdge, type Connection, type Node, useEdgesState, useNodesState } from '@xyflow/react';
import '@xyflow/react/dist/style.css';

import {
  applyGraphPatch,
  bindSessionToAsset,
  cancelRun,
  createProject,
  createProjectAsset,
  createSession,
  createSocketControl,
  createSocketSink,
  fetchContract,
  getBlueprintDocument,
  getDebugCallStack,
  getDebugStatus,
  getDebugWatchValues,
  getEvents,
  getProjectHistory,
  getReport,
  getRun,
  getSimulationStatus,
  getSnapshot,
  getTraceEvents,
  inspectPlugin,
  installPlugin,
  listPlugins,
  listProjectAssets,
  loadInstalledSample,
  pauseRun,
  openProject,
  debugAction,
  resumeRun,
  redoProject,
  setDebugBreakpoints,
  setDebugWatches,
  startDebugRun,
  startRun,
  uploadPlugin,
  undoProject,
  validateGraph,
  type EventsResponse,
  type FileContentResponse,
  type PluginInspectResponse,
  type ProjectAssetEntry,
  type ProjectResponse,
  type RunResponse,
} from '../api/client';
import { initialEdges, initialNodes } from '../blueprint/initialGraph';
import {
  controlKindForField,
  normalizeFieldInput,
  parseDefaultValue,
  parseFieldHandle,
  payloadDraftsForNodes,
  sanitizeId,
  setPathValue,
  sinkKindForField,
} from '../blueprint/schemaInterpreter';
import { graphToReactFlow, pluginKey } from '../blueprint/toReactFlow';
import { PluginNode, type PluginNodeData, type PortFieldView, type PortView } from '../components/PluginNode';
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
import { mapRuntimeEventsToNodeStates } from './runtimeStatus';
import { ScratchNodeLibrary } from './scratch/ScratchNodeLibrary';
import {
  enrichNodeData,
  handlesFromEdges,
  parseSnapshotSummary,
  pluginNodeFromInspect,
  shortPath,
  toTraceEvents,
} from './scratch/scratchModel';
import { useStudio } from './StudioContext';
import { StudioShell } from './StudioShell';
import type { StudioProblem, StudioSimulationStatus } from './studioState';

const bellhopPluginId = 'openocean.acoustic.bellhop2d';
const bellhopPluginVersion = '0.1.0';
const defaultApkgPath =
  'E:/phD_sysu/Framework/OpenOcean-Bellhop/build/apkg/openocean.acoustic.bellhop2d-0.1.0.apkg';

export function ScratchStudio() {
  const { state: studioState, dispatch } = useStudio();
  const [nodes, setNodes, onNodesChange] = useNodesState(initialNodes);
  const [edges, setEdges, onEdgesChange] = useEdgesState(initialEdges);
  const [apkgPath, setApkgPath] = useState(defaultApkgPath);
  const [sessionId, setSessionId] = useState(`ui.oob.${Date.now()}`);
  const [graphRevision, setGraphRevision] = useState(0);
  const [activeRunId, setActiveRunId] = useState('');
  const [eventSequence, setEventSequence] = useState(0);
  const [events, setEvents] = useState<Array<Record<string, unknown>>>([]);
  const [snapshot, setSnapshot] = useState<FileContentResponse | null>(null);
  const [report, setReport] = useState<FileContentResponse | null>(null);
  const [previewMode, setPreviewMode] = useState<'log' | 'snapshot' | 'report'>('log');
  const [autoLoadedRunId, setAutoLoadedRunId] = useState('');
  const [operationLog, setOperationLog] = useState<string[]>([]);
  const [pluginMetadata, setPluginMetadata] = useState<Record<string, PluginInspectResponse>>({});
  const [selectedPluginId, setSelectedPluginId] = useState(bellhopPluginId);
  const [selectedPluginVersion, setSelectedPluginVersion] = useState(bellhopPluginVersion);
  const [nodePayloadDrafts, setNodePayloadDrafts] = useState<Record<string, Record<string, unknown>>>({});
  const [projectRoot, setProjectRoot] = useState('E:/phD_sysu/Framework/OpenOceanProjects/OpenOceanProject');
  const [project, setProject] = useState<ProjectResponse['project'] | null>(null);
  const [debugSessionId, setDebugSessionId] = useState('');

  const contractQuery = useQuery({ queryKey: ['contract'], queryFn: ({ signal }) => fetchContract(signal), retry: 1 });
  const pluginsQuery = useQuery({
    queryKey: ['plugins'],
    queryFn: ({ signal }) => listPlugins(signal),
    refetchInterval: 8000,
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
        assetId: 'scratch.oob',
        name: 'OOB Scratch Blueprint',
        assetType: 'scratch',
        sessionId,
        revision: graphRevision,
        digest: '',
      },
    });
  }, [dispatch, graphRevision, project, sessionId]);

  useEffect(() => {
    if (!project || !studioState.activeAssetId || studioState.activeAssetId === 'scratch.oob') return;
    const activeAsset = studioState.openAssets.find((asset) => asset.assetId === studioState.activeAssetId);
    if (!activeAsset || activeAsset.sessionId === sessionId) return;

    let canceled = false;
    void getBlueprintDocument(activeAsset.sessionId)
      .then((document) => {
        if (canceled) return;
        const converted = graphToReactFlow(document.graph_json, { pluginMetadata });
        setSessionId(activeAsset.sessionId);
        setNodes(converted.nodes);
        setEdges(converted.edges);
        setGraphRevision(document.graph_revision);
        setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes));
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
    if (!activeRunId || runQuery.data?.lifecycle !== 'completed' || autoLoadedRunId === activeRunId) return;
    setAutoLoadedRunId(activeRunId);
    void (async () => {
      try {
        const [snapshotContent, reportContent] = await Promise.all([getSnapshot(activeRunId), getReport(activeRunId)]);
        setSnapshot(snapshotContent);
        setReport(reportContent);
        setPreviewMode('report');
        appendLog(`result loaded ${shortPath(snapshotContent.path)}`);
      } catch (error) {
        appendError(error);
      }
    })();
  }, [activeRunId, autoLoadedRunId, runQuery.data?.lifecycle]);

  const nodeTypes = useMemo(() => ({ pluginNode: PluginNode, valueControlNode: ValueControlNode, sinkNode: SinkNode }), []);
  const run = runQuery.data;
  const debugState = String(debugStatusQuery.data?.debug.state ?? '');
  const resultSummary = useMemo(() => parseSnapshotSummary(snapshot?.content), [snapshot]);
  const selectedNodeId = studioState.selectedNodeId;
  const selectedNode = nodes.find((node) => node.id === selectedNodeId);
  const selectedPayloadDraft = selectedNodeId ? nodePayloadDrafts[selectedNodeId] ?? {} : {};
  const graphEditDisabled = run?.lifecycle === 'running' || run?.lifecycle === 'paused';
  const connectedHandles = useMemo(() => handlesFromEdges(edges), [edges]);
  const runtimeStates = useMemo(() => mapRuntimeEventsToNodeStates(events), [events]);
  const flowNodes = nodes.map((node) => enrichNodeData(
    node,
    nodePayloadDrafts[node.id] ?? {},
    connectedHandles,
    graphEditDisabled,
    runtimeStates,
    createControlForField,
    createSinkForField,
  ));
  const selectedPlugin = pluginsQuery.data?.packages.find(
    (item) => item.plugin_id === selectedPluginId && item.plugin_version === selectedPluginVersion,
  ) ?? pluginsQuery.data?.packages[0];
  const traceEvents = useMemo(
    () => toTraceEvents(traceQuery.data?.events ?? events),
    [events, traceQuery.data?.events],
  );
  const problems = useMemo<StudioProblem[]>(() => operationLog
    .filter((entry) => entry.includes('error:'))
    .map((entry, index) => ({ id: `error.${index}.${entry}`, severity: 'error', message: entry, source: 'Scratch/OOB' })), [operationLog]);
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
      await pluginsQuery.refetch();
    },
    onError: appendError,
  });
  const uploadMutation = useMutation({
    mutationFn: (files: FileList) => uploadPlugin(files),
    onSuccess: async (installed) => {
      appendLog(`uploaded ${installed.plugin_id}@${installed.plugin_version}`);
      setSelectedPluginId(installed.plugin_id);
      setSelectedPluginVersion(installed.plugin_version);
      await pluginsQuery.refetch();
    },
    onError: appendError,
  });
  const sessionMutation = useMutation({
    mutationFn: () => createSession(sessionId),
    onSuccess: (session) => { setGraphRevision(session.graph_revision); appendLog(`session ready ${session.session_id}`); },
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
      const converted = graphToReactFlow(graphResponse.graph_json, { pluginMetadata: nextMetadata });
      setNodes(converted.nodes);
      setEdges(converted.edges);
      setGraphRevision(graphResponse.graph_revision);
      selectNode(converted.nodes[0]?.id ?? '');
      setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes, inspected.sample_payload_json));
      appendLog(`loaded sample graph ${graphResponse.graph_json.id}`);
    },
    onError: appendError,
  });
  const addPluginNodeMutation = useMutation({
    mutationFn: async () => {
      const pluginId = selectedPlugin?.plugin_id ?? selectedPluginId;
      const pluginVersion = selectedPlugin?.plugin_version ?? selectedPluginVersion;
      const inspected = await inspectPlugin(pluginId, pluginVersion);
      const graphNode = pluginNodeFromInspect(inspected);
      const operations: Array<Record<string, unknown>> = [{ kind: 'add_node', node: graphNode }];
      if (inspected.sample_payload_json && Object.keys(inspected.sample_payload_json).length > 0) {
        operations.push({ kind: 'set_node_payload_json', node_id: graphNode.id, payload_json: JSON.stringify(inspected.sample_payload_json) });
      }
      await applyGraphPatch(sessionId, operations);
      const graphResponse = await getBlueprintDocument(sessionId);
      return { graphResponse, inspected, graphNodeId: graphNode.id };
    },
    onSuccess: ({ graphResponse, inspected, graphNodeId }) => {
      const nextMetadata = { ...pluginMetadata, [pluginKey(inspected.plugin_id, inspected.plugin_version)]: inspected };
      setPluginMetadata(nextMetadata);
      const converted = graphToReactFlow(graphResponse.graph_json, { pluginMetadata: nextMetadata });
      setNodes(converted.nodes);
      setEdges(converted.edges);
      setGraphRevision(graphResponse.graph_revision);
      setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes, inspected.sample_payload_json));
      selectNode(graphNodeId);
      appendLog(`plugin node added ${graphNodeId}`);
    },
    onError: appendError,
  });
  const validateMutation = useMutation({
    mutationFn: () => validateGraph(sessionId),
    onSuccess: (result) => appendLog(`validate ${result.ok ? 'ok' : 'failed'}`),
    onError: appendError,
  });
  const runMutation = useMutation({
    mutationFn: () => startRun(sessionId, `ui-manual-${Date.now()}`, 'OpenOcean Studio manual blueprint'),
    onSuccess: beginRun,
    onError: appendError,
  });
  const debugRunMutation = useMutation({
    mutationFn: async () => {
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
    },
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

  const isBusy = installMutation.isPending || uploadMutation.isPending || sessionMutation.isPending
    || loadSampleMutation.isPending || addPluginNodeMutation.isPending || validateMutation.isPending || runMutation.isPending
    || createProjectMutation.isPending || openProjectMutation.isPending || createAssetMutation.isPending;

  function selectNode(nodeId: string) {
    dispatch({ type: 'node/select', nodeId });
  }

  function addBreakpoint(boundary: 'before_node' | 'after_node' | 'event') {
    if (!selectedNodeId || boundary === 'event') return;
    const breakpoint = {
      id: `${boundary}.${selectedNodeId}`,
      nodeId: selectedNodeId,
      boundary,
      enabled: true,
      assetId: studioState.activeAssetId === 'scratch.oob' ? undefined : studioState.activeAssetId,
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

  function beginRun(started: RunResponse) {
    setActiveRunId(started.run_id);
    setEventSequence(0);
    setEvents([]);
    setSnapshot(null);
    setReport(null);
    setPreviewMode('log');
    setAutoLoadedRunId('');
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
      const result = await applyGraphPatch(sessionId, [{ kind: 'set_node_payload_json', node_id: selectedNodeId, payload_json: JSON.stringify(nodePayloadDrafts[selectedNodeId] ?? {}) }], graphRevision);
      setGraphRevision(result.graph_revision);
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
      const result = await applyGraphPatch(sessionId, [{
        kind: 'set_node_metadata',
        node_id: node.id,
        metadata,
      }], graphRevision);
      setGraphRevision(result.graph_revision);
      setNodes((currentNodes) => currentNodes.map((item) => item.id === node.id
        ? { ...item, data: { ...item.data, authoringMetadata: metadata } }
        : item));
      appendLog(`node position saved ${node.id}`);
    } catch (error) {
      appendError(error);
    }
  }

  async function createControlForField(nodeId: string, port: PortView, field: PortFieldView) {
    if (graphEditDisabled) return appendLog('control creation blocked: active run');
    if (!nodes.some((node) => node.id === nodeId)) return;
    try {
      const mutation = await createSocketControl(sessionId, {
        target_node_id: nodeId,
        target_pin_id: port.id,
        target_field: field.id,
        control_kind: controlKindForField(field),
        value: parseDefaultValue(field),
      });
      const converted = graphToReactFlow(mutation.graph_json, { pluginMetadata });
      setNodes(converted.nodes);
      setEdges(converted.edges);
      setGraphRevision(mutation.graph_revision);
      setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes));
      selectNode(mutation.created_node_id ?? nodeId);
      appendLog(`control linked ${mutation.created_node_id ?? 'control'} -> ${field.id}`);
    } catch (error) {
      appendError(error);
    }
  }

  async function createSinkForField(nodeId: string, port: PortView, field: PortFieldView, sinkKind: 'save' | 'plot') {
    if (graphEditDisabled) return appendLog('sink creation blocked: active run');
    if (!nodes.some((node) => node.id === nodeId)) return;
    try {
      const mutation = await createSocketSink(sessionId, {
        source_node_id: nodeId,
        source_pin_id: port.id,
        source_field: field.id,
        sink_kind: sinkKindForField(field, sinkKind),
        path: `${sanitizeId(field.id)}.${sinkKind === 'plot' ? 'preview' : 'json'}`,
      });
      const converted = graphToReactFlow(mutation.graph_json, { pluginMetadata });
      setNodes(converted.nodes);
      setEdges(converted.edges);
      setGraphRevision(mutation.graph_revision);
      setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes));
      selectNode(mutation.created_node_id ?? nodeId);
      appendLog(`sink linked ${field.id} -> ${mutation.created_node_id ?? 'sink'}`);
    } catch (error) {
      appendError(error);
    }
  }

  async function connectFields(connection: Connection) {
    if (graphEditDisabled) return appendLog('field connection blocked: active run');
    const sourceHandle = parseFieldHandle(connection.sourceHandle);
    const targetHandle = parseFieldHandle(connection.targetHandle);
    if (!connection.source || !connection.target || !sourceHandle || !targetHandle) return appendLog('field connection ignored: missing endpoint');
    const edgeId = `ui-${connection.source}-${sourceHandle.pin}-${connection.target}-${targetHandle.pin}`;
    try {
      const result = await applyGraphPatch(sessionId, [{
        kind: 'add_edge',
        edge: {
          id: edgeId,
          from_node_id: connection.source,
          from_pin_id: sourceHandle.pin,
          to_node_id: connection.target,
          to_pin_id: targetHandle.pin,
          kind: 'data',
          field_bindings: [{
            target_field: targetHandle.field,
            source: { type: 'upstream_field', node_id: connection.source, field_path: sourceHandle.field, value: '', parameter_name: '' },
            mapping: [],
          }],
        },
      }]);
      setGraphRevision(result.graph_revision);
      setEdges((current) => addEdge({ ...connection, id: `${edgeId}-${sourceHandle.field}-${targetHandle.field}`, animated: true, label: `${sourceHandle.field} -> ${targetHandle.field}` }, current));
      appendLog(`field linked ${sourceHandle.field} -> ${targetHandle.field}`);
    } catch (error) {
      appendError(error);
    }
  }

  async function openProjectAsset(asset: ProjectAssetEntry) {
    if (!project) return;
    try {
      const assetSession = `studio.${asset.asset_id}.${Date.now()}`;
      await createSession(assetSession);
      await bindSessionToAsset(assetSession, project.project_id, asset.asset_id);
      const document = await getBlueprintDocument(assetSession);
      const converted = graphToReactFlow(document.graph_json, { pluginMetadata });
      setSessionId(assetSession);
      setNodes(converted.nodes);
      setEdges(converted.edges);
      setGraphRevision(document.graph_revision);
      setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes));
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

  async function refreshProjectAssetDocument() {
    if (!project || !sessionId || studioState.activeAssetId === 'scratch.oob') return;
    const document = await getBlueprintDocument(sessionId);
    const converted = graphToReactFlow(document.graph_json, { pluginMetadata });
    setNodes(converted.nodes);
    setEdges(converted.edges);
    setGraphRevision(document.graph_revision);
    setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes));
  }

  function runAll() {
    void (async () => {
      try {
        const freshSession = `ui.oob.${Date.now()}`;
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
        setGraphRevision(session.graph_revision);
        appendLog(`session ready ${session.session_id}`);
        await loadInstalledSample(freshSession, pluginId, pluginVersion);
        const [graphResponse, inspected] = await Promise.all([getBlueprintDocument(freshSession), inspectPlugin(pluginId, pluginVersion)]);
        const nextMetadata = { ...pluginMetadata, [pluginKey(inspected.plugin_id, inspected.plugin_version)]: inspected };
        setPluginMetadata(nextMetadata);
        const converted = graphToReactFlow(graphResponse.graph_json, { pluginMetadata: nextMetadata });
        setNodes(converted.nodes);
        setEdges(converted.edges);
        setGraphRevision(graphResponse.graph_revision);
        selectNode(converted.nodes[0]?.id ?? '');
        setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes, inspected.sample_payload_json));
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
          validateDisabled={!sessionId || validateMutation.isPending}
          runDisabled={!sessionId || runMutation.isPending}
          debugDisabled={!sessionId || debugRunMutation.isPending || graphEditDisabled}
          debugControlDisabled={debugState !== 'paused' || debugActionMutation.isPending}
          pauseDisabled={run?.lifecycle !== 'running' || pauseMutation.isPending}
          cancelDisabled={!run || !['running', 'paused'].includes(run.lifecycle) || cancelMutation.isPending}
          resumeDisabled={run?.lifecycle !== 'paused' || resumeMutation.isPending}
          undoDisabled={!project || graphEditDisabled || undoMutation.isPending}
          redoDisabled={!project || graphEditDisabled || redoMutation.isPending}
          workspaceLabel={project?.name ?? 'Scratch Workspace'}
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
      />}
      nodeLibrary={
        <ScratchNodeLibrary
          apkgPath={apkgPath}
          sessionId={sessionId}
          plugins={pluginsQuery.data?.packages ?? []}
          selectedPluginKey={`${selectedPluginId}@${selectedPluginVersion}`}
          busy={isBusy}
          graphEditDisabled={graphEditDisabled}
          onApkgPathChange={setApkgPath}
          onSessionIdChange={setSessionId}
          onPluginSelect={(pluginId, pluginVersion) => { setSelectedPluginId(pluginId); setSelectedPluginVersion(pluginVersion); }}
          onUpload={(files) => uploadMutation.mutate(files)}
          onInstall={() => installMutation.mutate()}
          onCreateSession={() => sessionMutation.mutate()}
          onLoadSample={() => loadSampleMutation.mutate()}
          onAddPluginNode={() => addPluginNodeMutation.mutate()}
          onValidate={() => validateMutation.mutate()}
          onRunAll={runAll}
        />
      }
      editor={
        <BlueprintCanvas
          nodes={flowNodes}
          edges={edges}
          nodeTypes={nodeTypes}
          onNodesChange={onNodesChange}
          onEdgesChange={onEdgesChange}
          onNodeSelect={selectNode}
          onNodeDragStop={(node) => void persistNodePosition(node)}
          onConnect={(connection) => void connectFields(connection)}
        />
      }
      inspector={
        <ScratchInspectorPanel
          contract={contractQuery.data}
          contractLoading={contractQuery.isLoading}
          contractError={Boolean(contractQuery.error)}
          selectedNode={selectedNode}
          payload={selectedPayloadDraft}
          connectedHandles={connectedHandles}
          graphEditDisabled={graphEditDisabled}
          activeRunId={activeRunId}
          run={run}
          resultSummary={resultSummary}
          onPayloadChange={updateSelectedNodePayload}
          onPayloadApply={() => void applySelectedNodePayload()}
          onLoadSnapshot={() => snapshotMutation.mutate()}
          onLoadReport={() => reportMutation.mutate()}
        />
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
      callStack={<CallStackPanel frames={studioState.callStack} />}
      problems={<ProblemsPanel problems={problems} />}
      output={<OutputPanel mode={previewMode} snapshot={snapshot} report={report} operationLog={operationLog} resultSummary={resultSummary} onModeChange={setPreviewMode} />}
      history={<HistoryPanel transactions={projectHistoryQuery.data?.transactions ?? []} />}
      trace={<TracePanel events={traceEvents} availability={contractQuery.error || traceQuery.error ? 'degraded' : traceQuery.isLoading ? 'loading' : traceEvents.length > 0 ? 'ready' : 'empty'} />}
      simulation={<SimulationPanel status={simulationStatus} availability={!activeRunId ? 'empty' : simulationQuery.isLoading ? 'loading' : simulationQuery.error ? 'degraded' : 'ready'} />}
    />
  );
}
