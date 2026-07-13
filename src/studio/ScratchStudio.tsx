import { useEffect, useMemo, useState } from 'react';
import { useMutation, useQuery } from '@tanstack/react-query';
import { addEdge, type Connection, useEdgesState, useNodesState } from '@xyflow/react';
import '@xyflow/react/dist/style.css';

import {
  applyGraphPatch,
  cancelRun,
  createSession,
  createSocketControl,
  createSocketSink,
  fetchContract,
  getBlueprintDocument,
  getEvents,
  getReport,
  getRun,
  getSimulationStatus,
  getSnapshot,
  inspectPlugin,
  installPlugin,
  listPlugins,
  loadInstalledSample,
  pauseRun,
  resumeRun,
  startRun,
  uploadPlugin,
  validateGraph,
  type EventsResponse,
  type FileContentResponse,
  type PluginInspectResponse,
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
import { PluginNode, type PortFieldView, type PortView } from '../components/PluginNode';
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

  const contractQuery = useQuery({ queryKey: ['contract'], queryFn: ({ signal }) => fetchContract(signal), retry: 1 });
  const pluginsQuery = useQuery({
    queryKey: ['plugins'],
    queryFn: ({ signal }) => listPlugins(signal),
    refetchInterval: 8000,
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

  useEffect(() => {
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
  }, [dispatch, graphRevision, sessionId]);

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
  const traceEvents = useMemo(() => toTraceEvents(events), [events]);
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

  const isBusy = installMutation.isPending || uploadMutation.isPending || sessionMutation.isPending
    || loadSampleMutation.isPending || addPluginNodeMutation.isPending || validateMutation.isPending || runMutation.isPending;

  function selectNode(nodeId: string) {
    dispatch({ type: 'node/select', nodeId });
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
      const result = await applyGraphPatch(sessionId, [{ kind: 'set_node_payload_json', node_id: selectedNodeId, payload_json: JSON.stringify(nodePayloadDrafts[selectedNodeId] ?? {}) }]);
      setGraphRevision(result.graph_revision);
      appendLog(`node payload updated ${selectedNodeId}`);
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
          onPause={() => pauseMutation.mutate()}
          onCancel={() => cancelMutation.mutate()}
          onResume={() => resumeMutation.mutate()}
          validateDisabled={!sessionId || validateMutation.isPending}
          runDisabled={!sessionId || runMutation.isPending}
          pauseDisabled={run?.lifecycle !== 'running' || pauseMutation.isPending}
          cancelDisabled={!run || !['running', 'paused'].includes(run.lifecycle) || cancelMutation.isPending}
          resumeDisabled={run?.lifecycle !== 'paused' || resumeMutation.isPending}
        />
      }
      projectExplorer={<ProjectExplorer />}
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
      breakpoints={<BreakpointsPanel breakpoints={studioState.breakpoints} />}
      watch={<WatchPanel watches={studioState.watches} />}
      callStack={<CallStackPanel frames={studioState.callStack} />}
      problems={<ProblemsPanel problems={problems} />}
      output={<OutputPanel mode={previewMode} snapshot={snapshot} report={report} operationLog={operationLog} resultSummary={resultSummary} onModeChange={setPreviewMode} />}
      history={<HistoryPanel />}
      trace={<TracePanel events={traceEvents} availability={contractQuery.error ? 'degraded' : traceEvents.length > 0 ? 'ready' : 'empty'} />}
      simulation={<SimulationPanel status={simulationStatus} availability={!activeRunId ? 'empty' : simulationQuery.isLoading ? 'loading' : simulationQuery.error ? 'degraded' : 'ready'} />}
    />
  );
}
