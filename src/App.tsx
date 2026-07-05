import { useEffect, useMemo, useState } from 'react';
import { QueryClient, QueryClientProvider, useMutation, useQuery } from '@tanstack/react-query';
import {
  addEdge,
  Background,
  BackgroundVariant,
  type Connection,
  Controls,
  type Edge,
  MiniMap,
  type Node,
  ReactFlow,
  useEdgesState,
  useNodesState,
} from '@xyflow/react';
import '@xyflow/react/dist/style.css';

import {
  applyGraphPatch,
  createSession,
  fetchContract,
  getEvents,
  getGraph,
  getReport,
  getRun,
  getSnapshot,
  inspectPlugin,
  installPlugin,
  listPlugins,
  loadInstalledSample,
  startRun,
  validateGraph,
  type EventsResponse,
  type FileContentResponse,
  type PluginInspectResponse,
  type RunResponse,
} from './api/client';
import { initialEdges, initialNodes } from './blueprint/initialGraph';
import { graphToReactFlow, pluginKey } from './blueprint/toReactFlow';
import { PluginNode, type PluginNodeData, type PortFieldView, type PortView } from './components/PluginNode';
import { SinkNode, type SinkNodeData } from './components/SinkNode';
import { Toolbar } from './components/Toolbar';
import { ValueControlNode, type ValueControlNodeData } from './components/ValueControlNode';
import './styles.css';

const queryClient = new QueryClient();
const bellhopPluginId = 'openocean.acoustic.bellhop2d';
const bellhopPluginVersion = '0.1.0';
const defaultApkgPath =
  'E:/phD_sysu/Framework/OpenOcean-Bellhop/build/apkg/openocean.acoustic.bellhop2d-0.1.0.apkg';

function Studio() {
  const [nodes, setNodes, onNodesChange] = useNodesState(initialNodes);
  const [edges, setEdges, onEdgesChange] = useEdgesState(initialEdges);
  const [apkgPath, setApkgPath] = useState(defaultApkgPath);
  const [sessionId, setSessionId] = useState(`ui.oob.${new Date().getTime()}`);
  const [activeRunId, setActiveRunId] = useState('');
  const [eventSequence, setEventSequence] = useState(0);
  const [events, setEvents] = useState<Array<Record<string, unknown>>>([]);
  const [snapshot, setSnapshot] = useState<FileContentResponse | null>(null);
  const [report, setReport] = useState<FileContentResponse | null>(null);
  const [previewMode, setPreviewMode] = useState<'log' | 'snapshot' | 'report'>('log');
  const [autoLoadedRunId, setAutoLoadedRunId] = useState('');
  const [operationLog, setOperationLog] = useState<string[]>([]);
  const [pluginMetadata, setPluginMetadata] = useState<Record<string, PluginInspectResponse>>({});
  const [selectedNodeId, setSelectedNodeId] = useState('');
  const [nodePayloadDrafts, setNodePayloadDrafts] = useState<Record<string, Record<string, unknown>>>({});

  const contractQuery = useQuery({
    queryKey: ['contract'],
    queryFn: ({ signal }) => fetchContract(signal),
    retry: 1,
  });

  const pluginsQuery = useQuery({
    queryKey: ['plugins'],
    queryFn: ({ signal }) => listPlugins(signal),
    refetchInterval: 8000,
  });

  const runQuery = useQuery({
    queryKey: ['run', activeRunId],
    queryFn: ({ signal }) => getRun(activeRunId, signal),
    enabled: Boolean(activeRunId),
    refetchInterval: (query) => {
      const data = query.state.data as RunResponse | undefined;
      return data?.lifecycle === 'running' ? 1000 : false;
    },
  });

  const eventsQuery = useQuery({
    queryKey: ['events', activeRunId, eventSequence],
    queryFn: ({ signal }) => getEvents(activeRunId, eventSequence, signal),
    enabled: Boolean(activeRunId),
    refetchInterval: activeRunId && runQuery.data?.lifecycle === 'running' ? 1200 : false,
  });

  useEffect(() => {
    const data = eventsQuery.data as EventsResponse | undefined;
    if (!data) return;
    if (data.events.length > 0) {
      setEvents((current) => [...current, ...data.events].slice(-80));
    }
    if (data.next_sequence !== eventSequence) {
      setEventSequence(data.next_sequence);
    }
  }, [eventSequence, eventsQuery.data]);

  useEffect(() => {
    if (!activeRunId || runQuery.data?.lifecycle !== 'completed') return;
    if (autoLoadedRunId === activeRunId) return;
    setAutoLoadedRunId(activeRunId);
    void (async () => {
      try {
        const [snapshotContent, reportContent] = await Promise.all([
          getSnapshot(activeRunId),
          getReport(activeRunId),
        ]);
        setSnapshot(snapshotContent);
        setReport(reportContent);
        setPreviewMode('report');
        appendLog(`result loaded ${shortPath(snapshotContent.path)}`);
      } catch (error) {
        appendError(error);
      }
    })();
  }, [activeRunId, autoLoadedRunId, runQuery.data?.lifecycle]);

  const minimapStyle = useMemo(() => ({ backgroundColor: '#f8fafc' }), []);
  const nodeTypes = useMemo(
    () => ({
      pluginNode: PluginNode,
      valueControlNode: ValueControlNode,
      sinkNode: SinkNode,
    }),
    [],
  );
  const run = runQuery.data;
  const resultSummary = useMemo(() => parseSnapshotSummary(snapshot?.content), [snapshot]);
  const selectedNode = nodes.find((node) => node.id === selectedNodeId);
  const selectedPayloadDraft = selectedNodeId ? nodePayloadDrafts[selectedNodeId] ?? {} : {};
  const graphEditDisabled = run?.lifecycle === 'running' || run?.lifecycle === 'paused';
  const connectedHandles = useMemo(() => handlesFromEdges(edges), [edges]);
  const flowNodes = useMemo(
    () =>
      nodes.map((node) =>
        enrichNodeData(
          node,
          nodePayloadDrafts[node.id] ?? {},
          connectedHandles,
          graphEditDisabled,
          createControlForField,
          createSinkForField,
        ),
      ),
    [connectedHandles, graphEditDisabled, nodePayloadDrafts, nodes],
  );
  const selectedPlugin = pluginsQuery.data?.packages.find(
    (item) => item.plugin_id === bellhopPluginId,
  );

  const installMutation = useMutation({
    mutationFn: () => installPlugin(apkgPath),
    onSuccess: async (installed) => {
      appendLog(`installed ${installed.plugin_id}@${installed.plugin_version}`);
      await pluginsQuery.refetch();
    },
    onError: appendError,
  });

  const sessionMutation = useMutation({
    mutationFn: () => createSession(sessionId),
    onSuccess: (session) => appendLog(`session ready ${session.session_id}`),
    onError: appendError,
  });

  const loadSampleMutation = useMutation({
    mutationFn: async () => {
      await loadInstalledSample(sessionId, bellhopPluginId, bellhopPluginVersion);
      const [graphResponse, inspected] = await Promise.all([
        getGraph(sessionId),
        inspectPlugin(bellhopPluginId, bellhopPluginVersion),
      ]);
      return { graphResponse, inspected };
    },
    onSuccess: ({ graphResponse, inspected }) => {
      const nextMetadata = {
        ...pluginMetadata,
        [pluginKey(inspected.plugin_id, inspected.plugin_version)]: inspected,
      };
      setPluginMetadata(nextMetadata);
      const converted = graphToReactFlow(graphResponse.graph_json, { pluginMetadata: nextMetadata });
      setNodes(converted.nodes);
      setEdges(converted.edges);
      setSelectedNodeId(converted.nodes[0]?.id ?? '');
      setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes));
      appendLog(`loaded sample graph ${graphResponse.graph_json.id}`);
    },
    onError: appendError,
  });

  const validateMutation = useMutation({
    mutationFn: () => validateGraph(sessionId),
    onSuccess: (result) => appendLog(`validate ${result.ok ? 'ok' : 'failed'}`),
    onError: appendError,
  });

  const runMutation = useMutation({
    mutationFn: () =>
      startRun(sessionId, `ui-oob-${Date.now()}`, 'OpenOcean UI OOB smoke'),
    onSuccess: (started) => {
      setActiveRunId(started.run_id);
      setEventSequence(0);
      setEvents([]);
      setSnapshot(null);
      setReport(null);
      setPreviewMode('log');
      setAutoLoadedRunId('');
      appendLog(`run started ${started.run_id}`);
    },
    onError: appendError,
  });

  const snapshotMutation = useMutation({
    mutationFn: () => getSnapshot(activeRunId),
    onSuccess: (content) => {
      setSnapshot(content);
      setPreviewMode('snapshot');
      appendLog(`snapshot loaded ${shortPath(content.path)}`);
    },
    onError: appendError,
  });

  const reportMutation = useMutation({
    mutationFn: () => getReport(activeRunId),
    onSuccess: (content) => {
      setReport(content);
      setPreviewMode('report');
      appendLog(`report loaded ${shortPath(content.path)}`);
    },
    onError: appendError,
  });

  function appendLog(message: string) {
    setOperationLog((current) => [`${new Date().toLocaleTimeString()} ${message}`, ...current].slice(0, 10));
  }

  function appendError(error: unknown) {
    appendLog(error instanceof Error ? `error: ${error.message}` : 'error: unknown failure');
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
      const payload = nodePayloadDrafts[selectedNodeId] ?? {};
      await applyGraphPatch(sessionId, [
        {
          kind: 'set_node_payload_json',
          node_id: selectedNodeId,
          payload_json: JSON.stringify(payload),
        },
      ]);
      appendLog(`node payload updated ${selectedNodeId}`);
    } catch (error) {
      appendError(error);
    }
  }

  async function createControlForField(nodeId: string, port: PortView, field: PortFieldView) {
    if (graphEditDisabled) {
      appendLog('control creation blocked: active run');
      return;
    }
    const targetNode = nodes.find((node) => node.id === nodeId);
    if (!targetNode) return;
    const control = controlSpecForField(field);
    const controlId = uniqueNodeId(`control-${nodeId}-${sanitizeId(field.id)}`, nodes);
    const edgeId = `edge-${controlId}-to-${nodeId}-${sanitizeId(field.id)}`;
    const payload = controlPayloadForField(field, control.manifestNodeId);
    const graphNode = builtinValueControlGraphNode(controlId, control.label, control.manifestNodeId, {
      x: targetNode.position.x - 260,
      y: targetNode.position.y + 26,
    });
    const edge = fieldBindingEdge(
      edgeId,
      controlId,
      'value',
      nodeId,
      port.id,
      'value',
      field.id,
    );
    try {
      await applyGraphPatch(sessionId, [
        { kind: 'add_node', node: graphNode },
        { kind: 'set_node_payload_json', node_id: controlId, payload_json: payload },
        { kind: 'add_edge', edge },
      ]);
      setNodePayloadDrafts((current) => ({ ...current, [controlId]: payload }));
      setNodes((current) => [
        ...current,
        {
          id: controlId,
          type: 'valueControlNode',
          position: { x: graphNode.metadata.position_x, y: graphNode.metadata.position_y },
          data: {
            label: control.label,
            nodeId: controlId,
            manifestNodeId: control.manifestNodeId,
            valueKind: control.manifestNodeId.replace('Builtin.Value.', ''),
            value: payload.value,
          } as unknown as Record<string, unknown>,
        },
      ]);
      setEdges((current) =>
        addEdge(
          {
            id: `${edgeId}-value-${field.id}`,
            source: controlId,
            target: nodeId,
            sourceHandle: 'value::value',
            targetHandle: `${port.id}::${field.id}`,
            animated: true,
            label: `value -> ${field.id}`,
          },
          current,
        ),
      );
      appendLog(`control linked ${controlId} -> ${field.id}`);
    } catch (error) {
      appendError(error);
    }
  }

  async function createSinkForField(
    nodeId: string,
    port: PortView,
    field: PortFieldView,
    sinkKind: 'save' | 'plot',
  ) {
    if (graphEditDisabled) {
      appendLog('sink creation blocked: active run');
      return;
    }
    const sourceNode = nodes.find((node) => node.id === nodeId);
    if (!sourceNode) return;
    const sink = sinkSpecForField(field, sinkKind);
    const sinkId = uniqueNodeId(`${sink.idPrefix}-${nodeId}-${sanitizeId(field.id)}`, nodes);
    const edgeId = `edge-${nodeId}-${sanitizeId(field.id)}-to-${sinkId}`;
    const payload = sink.defaultPayload;
    const graphNode = builtinSinkGraphNode(sinkId, sink.label, sink.manifestNodeId, sink.inputPinId, {
      x: sourceNode.position.x + 420,
      y: sourceNode.position.y + 26,
    });
    const edge = fieldBindingEdge(
      edgeId,
      nodeId,
      port.id,
      sinkId,
      sink.inputPinId,
      field.id,
      'value',
    );
    try {
      await applyGraphPatch(sessionId, [
        { kind: 'add_node', node: graphNode },
        { kind: 'set_node_payload_json', node_id: sinkId, payload_json: payload },
        { kind: 'add_edge', edge },
      ]);
      setNodePayloadDrafts((current) => ({ ...current, [sinkId]: payload }));
      setNodes((current) => [
        ...current,
        {
          id: sinkId,
          type: 'sinkNode',
          position: { x: graphNode.metadata.position_x, y: graphNode.metadata.position_y },
          data: {
            label: sink.label,
            nodeId: sinkId,
            manifestNodeId: sink.manifestNodeId,
            sinkKind: sink.dataKind,
            inputPinId: sink.inputPinId,
            path: String(payload.path ?? ''),
          } as unknown as Record<string, unknown>,
        },
      ]);
      setEdges((current) =>
        addEdge(
          {
            id: `${edgeId}-${field.id}-value`,
            source: nodeId,
            target: sinkId,
            sourceHandle: `${port.id}::${field.id}`,
            targetHandle: `${sink.inputPinId}::value`,
            animated: true,
            label: `${field.id} -> value`,
          },
          current,
        ),
      );
      appendLog(`sink linked ${field.id} -> ${sink.label}`);
    } catch (error) {
      appendError(error);
    }
  }

  async function connectFields(connection: Connection) {
    if (graphEditDisabled) {
      appendLog('field connection blocked: active run');
      return;
    }
    const source = connection.source;
    const target = connection.target;
    const sourceHandle = parseFieldHandle(connection.sourceHandle);
    const targetHandle = parseFieldHandle(connection.targetHandle);
    if (!source || !target || !sourceHandle || !targetHandle) {
      appendLog('field connection ignored: missing endpoint');
      return;
    }
    const edgeId = `ui-${source}-${sourceHandle.pin}-${target}-${targetHandle.pin}`;
    const fieldBinding = {
      target_field: targetHandle.field,
      source: {
        type: 'upstream_field',
        node_id: source,
        field_path: sourceHandle.field,
        value: '',
        parameter_name: '',
      },
      mapping: [],
    };
    try {
      await applyGraphPatch(sessionId, [
        {
          kind: 'add_edge',
          edge: {
            id: edgeId,
            from_node_id: source,
            from_pin_id: sourceHandle.pin,
            to_node_id: target,
            to_pin_id: targetHandle.pin,
            kind: 'data',
            field_bindings: [fieldBinding],
          },
        },
      ]);
      setEdges((current) =>
        addEdge(
          {
            ...connection,
            id: `${edgeId}-${sourceHandle.field}-${targetHandle.field}`,
            animated: true,
            label: `${sourceHandle.field} -> ${targetHandle.field}`,
          },
          current,
        ),
      );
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
        const hasBellhop = currentPlugins.packages.some(
          (item) => item.plugin_id === bellhopPluginId && item.plugin_version === bellhopPluginVersion,
        );
        if (hasBellhop) {
          appendLog(`plugin already installed ${bellhopPluginId}@${bellhopPluginVersion}`);
        } else {
          const installed = await installPlugin(apkgPath);
          appendLog(`installed ${installed.plugin_id}@${installed.plugin_version}`);
          await pluginsQuery.refetch();
        }

        const session = await createSession(freshSession);
        appendLog(`session ready ${session.session_id}`);
        await loadInstalledSample(freshSession, bellhopPluginId, bellhopPluginVersion);
        const [graphResponse, inspected] = await Promise.all([
          getGraph(freshSession),
          inspectPlugin(bellhopPluginId, bellhopPluginVersion),
        ]);
        const nextMetadata = {
          ...pluginMetadata,
          [pluginKey(inspected.plugin_id, inspected.plugin_version)]: inspected,
        };
        setPluginMetadata(nextMetadata);
        const converted = graphToReactFlow(graphResponse.graph_json, { pluginMetadata: nextMetadata });
        setNodes(converted.nodes);
        setEdges(converted.edges);
        setSelectedNodeId(converted.nodes[0]?.id ?? '');
        setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes));
        appendLog(`loaded sample graph ${graphResponse.graph_json.id}`);

        const validated = await validateGraph(freshSession);
        appendLog(`validate ${validated.ok ? 'ok' : 'failed'}`);
        if (!validated.ok) return;
        const started = await startRun(
          freshSession,
          `ui-oob-${Date.now()}`,
          'OpenOcean UI OOB smoke',
        );
        setActiveRunId(started.run_id);
        setEventSequence(0);
        setEvents([]);
        setSnapshot(null);
        setReport(null);
        setPreviewMode('log');
        setAutoLoadedRunId('');
        appendLog(`run started ${started.run_id}`);
      } catch (error) {
        appendError(error);
      }
    })();
  }

  const isBusy =
    installMutation.isPending ||
    sessionMutation.isPending ||
    loadSampleMutation.isPending ||
    validateMutation.isPending ||
    runMutation.isPending;

  return (
    <div className="app-shell">
      <Toolbar
        onValidate={() => validateMutation.mutate()}
        onRun={() => runMutation.mutate()}
        validateDisabled={!sessionId || validateMutation.isPending}
        runDisabled={!sessionId || runMutation.isPending}
      />
      <main className="workspace">
        <aside className="library">
          <div className="library-heading">OOB Plugin Gate</div>
          <div className="form-stack">
            <label>
              <span>.apkg path</span>
              <input value={apkgPath} onChange={(event) => setApkgPath(event.target.value)} />
            </label>
            <label>
              <span>Session</span>
              <input value={sessionId} onChange={(event) => setSessionId(event.target.value)} />
            </label>
            <button type="button" onClick={() => installMutation.mutate()} disabled={installMutation.isPending}>
              Install Plugin
            </button>
            <button type="button" onClick={() => sessionMutation.mutate()} disabled={sessionMutation.isPending}>
              Create Session
            </button>
            <button type="button" onClick={() => loadSampleMutation.mutate()} disabled={loadSampleMutation.isPending}>
              Load OOB Sample
            </button>
            <button type="button" onClick={() => validateMutation.mutate()} disabled={validateMutation.isPending}>
              Validate Graph
            </button>
            <button className="primary-wide" type="button" onClick={runAll} disabled={isBusy}>
              Install + Run OOB
            </button>
          </div>
          <section className="panel-section">
            <div className="section-title">Installed</div>
            <div className="plugin-card">
              <strong>{selectedPlugin ? 'Bellhop ready' : 'Bellhop missing'}</strong>
              <span>{selectedPlugin?.plugin_version ?? 'not installed'}</span>
            </div>
            <div className="small-muted">{pluginsQuery.data?.package_count ?? 0} plugin package(s)</div>
          </section>
        </aside>
        <section className="canvas-region" aria-label="Blueprint canvas">
          <ReactFlow
            nodes={flowNodes}
            edges={edges}
            nodeTypes={nodeTypes}
            onNodesChange={onNodesChange}
            onEdgesChange={onEdgesChange}
            onNodeClick={(_, node) => setSelectedNodeId(node.id)}
            onConnect={(connection) => void connectFields(connection)}
            fitView
            minZoom={0.35}
            maxZoom={1.8}
          >
            <Background color="#cbd5e1" gap={22} variant={BackgroundVariant.Dots} />
            <MiniMap pannable zoomable style={minimapStyle} />
            <Controls position="bottom-left" />
          </ReactFlow>
        </section>
        <aside className="inspector">
          <section className="panel-section">
            <div className="section-title">Service</div>
            <dl className="facts">
              <dt>Status</dt>
              <dd>{contractQuery.isLoading ? 'loading' : contractQuery.error ? 'offline' : 'ready'}</dd>
              <dt>Contract</dt>
              <dd>{contractQuery.data?.contract_version ?? 'unknown'}</dd>
              <dt>Endpoints</dt>
              <dd>{contractQuery.data?.endpoints.length ?? 0}</dd>
            </dl>
          </section>
          <section className="panel-section">
            <div className="section-title">Field Payload</div>
            <SocketInspector
              node={selectedNode}
              payload={selectedPayloadDraft}
              connectedHandles={connectedHandles}
              onChange={updateSelectedNodePayload}
              onApply={() => void applySelectedNodePayload()}
              disabled={!selectedNodeId || graphEditDisabled}
            />
          </section>
          <section className="panel-section">
            <div className="section-title">Run Status</div>
            <dl className="facts">
              <dt>Run</dt>
              <dd>{activeRunId || 'none'}</dd>
              <dt>Lifecycle</dt>
              <dd>{run?.lifecycle ?? 'idle'}</dd>
              <dt>Snapshot</dt>
              <dd>{shortPath(run?.snapshot_path)}</dd>
              <dt>Report</dt>
              <dd>{shortPath(run?.report_path)}</dd>
              <dt>Outputs</dt>
              <dd>{resultSummary ? `${resultSummary.outputs.length} output(s)` : 'pending'}</dd>
            </dl>
            <div className="button-row">
              <button type="button" onClick={() => snapshotMutation.mutate()} disabled={!activeRunId}>
                Snapshot
              </button>
              <button type="button" onClick={() => reportMutation.mutate()} disabled={!activeRunId}>
                Report
              </button>
            </div>
          </section>
          <section className="panel-section">
            <div className="section-title">Events</div>
            <div className="event-list">
              {events.length === 0 ? (
                <span className="small-muted">No events yet</span>
              ) : (
                events.slice(-6).map((event, index) => (
                  <code key={`${index}-${JSON.stringify(event).slice(0, 30)}`}>
                    {JSON.stringify(event)}
                  </code>
                ))
              )}
            </div>
          </section>
          <section className="panel-section">
            <div className="section-title">Result Summary</div>
            {resultSummary ? (
              <div className="result-summary">
                <div>
                  <strong>{resultSummary.outcome}</strong>
                  <span>{resultSummary.graphId}</span>
                </div>
                {resultSummary.outputs.map((output) => (
                  <div className="output-row" key={output.id}>
                    <strong>{output.id}</strong>
                    <span>{output.schemaId}</span>
                    <code>{output.sizeBytes} bytes · {output.digest.slice(0, 18)}...</code>
                  </div>
                ))}
              </div>
            ) : (
              <span className="small-muted">Run completion will load result facts automatically.</span>
            )}
          </section>
          <section className="panel-section">
            <div className="section-title">Artifacts</div>
            <div className="segmented">
              <button
                type="button"
                className={previewMode === 'log' ? 'active' : ''}
                onClick={() => setPreviewMode('log')}
              >
                Log
              </button>
              <button
                type="button"
                className={previewMode === 'snapshot' ? 'active' : ''}
                onClick={() => setPreviewMode('snapshot')}
                disabled={!snapshot}
              >
                Snapshot
              </button>
              <button
                type="button"
                className={previewMode === 'report' ? 'active' : ''}
                onClick={() => setPreviewMode('report')}
                disabled={!report}
              >
                Report
              </button>
            </div>
            <pre className="artifact-preview">
              {artifactPreview(previewMode, snapshot, report, operationLog)}
            </pre>
          </section>
        </aside>
      </main>
    </div>
  );
}

export default function App() {
  return (
    <QueryClientProvider client={queryClient}>
      <Studio />
    </QueryClientProvider>
  );
}

function shortPath(path?: string) {
  if (!path) return 'none';
  const normalized = path.replaceAll('\\', '/');
  const parts = normalized.split('/');
  return parts.slice(-3).join('/');
}

interface SnapshotSummary {
  graphId: string;
  outcome: string;
  outputs: Array<{
    id: string;
    schemaId: string;
    sizeBytes: number;
    digest: string;
  }>;
}

interface SocketInspectorProps {
  node?: Node;
  payload: Record<string, unknown>;
  connectedHandles: Set<string>;
  onChange: (field: PortFieldView, rawValue: unknown) => void;
  onApply: () => void;
  disabled: boolean;
}

function SocketInspector({
  node,
  payload,
  connectedHandles,
  onChange,
  onApply,
  disabled,
}: SocketInspectorProps) {
  if (!node) return <span className="small-muted">Select a node</span>;
  if (node.type === 'valueControlNode') {
    const data = node.data as unknown as ValueControlNodeData;
    const valueField = controlValueField(data, payload);
    return (
      <div className="field-editor">
        <div className="selected-node-title">
          <strong>{data.label}</strong>
          <span>{data.manifestNodeId}</span>
        </div>
        <label className="field-editor-row">
          <span>Value</span>
          <FieldInput
            field={valueField}
            value={payload.value}
            disabled={disabled}
            onChange={(value) => onChange(valueField, value)}
          />
        </label>
        <button type="button" onClick={onApply} disabled={disabled}>
          Apply Control
        </button>
      </div>
    );
  }

  if (node.type === 'sinkNode') {
    const data = node.data as unknown as SinkNodeData;
    const pathField: PortFieldView = {
      id: 'path',
      label: 'Output path',
      type: 'string',
      required: false,
      group: 'Sink',
      visibility: 'primary',
      widget: 'text',
      connectable: false,
    };
    return (
      <div className="field-editor">
        <div className="selected-node-title">
          <strong>{data.label}</strong>
          <span>{data.manifestNodeId}</span>
        </div>
        <label className="field-editor-row">
          <span>{data.sinkKind === 'plot-preview' ? 'Preview path' : 'Save path'}</span>
          <FieldInput
            field={pathField}
            value={payload.path}
            disabled={disabled}
            onChange={(value) => onChange(pathField, value)}
          />
        </label>
        <button type="button" onClick={onApply} disabled={disabled}>
          Apply Sink
        </button>
      </div>
    );
  }

  const plugin = node.data as unknown as PluginNodeData;
  const inputFields = plugin.inputs.flatMap((port) =>
    port.fields
      .filter((field) => field.visibility !== 'hidden')
      .map((field) => ({ direction: 'input' as const, port, field })),
  );
  const outputFields = plugin.outputs.flatMap((port) =>
    port.fields
      .filter((field) => field.visibility !== 'hidden')
      .map((field) => ({ direction: 'output' as const, port, field })),
  );
  const fields = [...inputFields, ...outputFields];
  if (fields.length === 0) return <span className="small-muted">No declared field sockets</span>;

  const groups = groupSocketFields(fields);
  return (
    <div className="socket-inspector">
      <div className="selected-node-title">
        <strong>{plugin.label}</strong>
        <span>{plugin.manifestNodeId ?? plugin.nodeId}</span>
      </div>
      {groups.map(([group, groupFields]) => (
        <details
          className="field-editor-group"
          key={group}
          open={groupFields.some((item) => item.field.visibility === 'primary')}
        >
          <summary>{group}</summary>
          <div className="socket-field-list">
            {groupFields.map(({ direction, port, field }) => (
              <div className="socket-field-row" key={`${direction}:${port.id}:${field.id}`}>
                <div>
                  <strong>{field.label}</strong>
                  <span>{direction} 路 {port.id}</span>
                </div>
                <code>{field.type}{field.unit ? ` ${field.unit}` : ''}</code>
                <span className={connectedHandles.has(`${port.id}::${field.id}`) ? 'socket-status connected' : 'socket-status'}>
                  {connectedHandles.has(`${port.id}::${field.id}`) ? 'connected' : 'open'}
                </span>
              </div>
            ))}
          </div>
        </details>
      ))}
    </div>
  );
}

function FieldInput({
  field,
  value,
  disabled,
  onChange,
}: {
  field: PortFieldView;
  value: unknown;
  disabled: boolean;
  onChange: (value: unknown) => void;
}) {
  if (field.enumValues && field.enumValues.length > 0) {
    return (
      <select
        value={String(value ?? '')}
        disabled={disabled}
        onChange={(event) => onChange(event.target.value)}
      >
        {field.enumValues.map((item) => (
          <option value={item} key={item}>
            {item}
          </option>
        ))}
      </select>
    );
  }
  if (field.widget === 'checkbox' || field.type === 'bool') {
    return (
      <input
        type="checkbox"
        checked={Boolean(value)}
        disabled={disabled}
        onChange={(event) => onChange(event.target.checked)}
      />
    );
  }
  if (field.widget === 'json' || field.widget === 'array' || field.widget === 'object') {
    return (
      <textarea
        value={formatInputValue(value)}
        disabled={disabled}
        rows={3}
        onChange={(event) => onChange(event.target.value)}
      />
    );
  }
  return (
    <input
      type={field.widget === 'number' || field.type === 'float64' || field.type === 'int64' ? 'number' : 'text'}
      value={formatInputValue(value)}
      disabled={disabled}
      onChange={(event) => onChange(event.target.value)}
    />
  );
}

function parseSnapshotSummary(content?: string): SnapshotSummary | null {
  if (!content) return null;
  try {
    const snapshot = JSON.parse(content) as {
      metadata?: { graph_id?: string; outcome?: string };
      outputs?: Array<{
        id?: string;
        schema_id?: string;
        size_bytes?: number;
        digest?: string;
      }>;
    };
    return {
      graphId: snapshot.metadata?.graph_id ?? 'unknown graph',
      outcome: snapshot.metadata?.outcome ?? 'unknown',
      outputs: (snapshot.outputs ?? []).map((output, index) => ({
        id: output.id ?? `output.${index}`,
        schemaId: output.schema_id ?? 'unknown schema',
        sizeBytes: output.size_bytes ?? 0,
        digest: output.digest ?? 'no digest',
      })),
    };
  } catch {
    return null;
  }
}

function payloadDraftsForNodes(nodes: Array<{ id: string; data: unknown }>) {
  const drafts: Record<string, Record<string, unknown>> = {};
  nodes.forEach((node) => {
    if ((node as { type?: string }).type === 'valueControlNode') {
      const data = node.data as ValueControlNodeData;
      drafts[node.id] = { value: data.value ?? '' };
      return;
    }
    if ((node as { type?: string }).type === 'sinkNode') {
      const data = node.data as SinkNodeData;
      drafts[node.id] = data.path ? { path: data.path } : {};
      return;
    }
    const data = node.data as PluginNodeData | undefined;
    if (!data) return;
    drafts[node.id] = defaultPayloadForNode(data);
  });
  return drafts;
}

function defaultPayloadForNode(node: PluginNodeData) {
  const payload: Record<string, unknown> = {};
  node.inputs.forEach((port) => {
    port.fields.forEach((field) => {
      if (field.defaultValue === undefined || field.defaultValue === '') return;
      setPathValue(payload, field.id, parseDefaultValue(field));
    });
  });
  return payload;
}

function enrichNodeData(
  node: Node,
  payload: Record<string, unknown>,
  connectedHandles: Set<string>,
  disabled: boolean,
  onCreateControl: (nodeId: string, port: PortView, field: PortFieldView) => void,
  onCreateSink: (nodeId: string, port: PortView, field: PortFieldView, sinkKind: 'save' | 'plot') => void,
): Node {
  if (node.type === 'pluginNode') {
    const data = node.data as unknown as PluginNodeData;
    return {
      ...node,
      data: {
        ...data,
        disabled,
        connectedHandles: [...connectedHandles],
        onCreateControl,
        onCreateSink,
      } as unknown as Record<string, unknown>,
    };
  }
  if (node.type === 'valueControlNode') {
    const data = node.data as unknown as ValueControlNodeData;
    return {
      ...node,
      data: {
        ...data,
        value: payload.value,
      } as unknown as Record<string, unknown>,
    };
  }
  if (node.type === 'sinkNode') {
    const data = node.data as unknown as SinkNodeData;
    return {
      ...node,
      data: {
        ...data,
        path: typeof payload.path === 'string' ? payload.path : data.path,
      } as unknown as Record<string, unknown>,
    };
  }
  return node;
}

function handlesFromEdges(edges: Edge[]): Set<string> {
  const handles = new Set<string>();
  edges.forEach((edge) => {
    if (edge.sourceHandle) handles.add(String(edge.sourceHandle));
    if (edge.targetHandle) handles.add(String(edge.targetHandle));
  });
  return handles;
}

function controlValueField(
  data: ValueControlNodeData,
  payload: Record<string, unknown>,
): PortFieldView {
  const options = Array.isArray(payload.options)
    ? payload.options.filter((item): item is string => typeof item === 'string')
    : undefined;
  const kind = data.manifestNodeId.replace('Builtin.Value.', '');
  return {
    id: 'value',
    label: 'Value',
    type: controlTypeName(kind),
    required: true,
    group: 'Control',
    visibility: 'primary',
    widget: controlWidgetName(kind),
    connectable: false,
    enumValues: options,
  };
}

function controlTypeName(kind: string): string {
  if (kind === 'Number') return 'float64';
  if (kind === 'Bool') return 'bool';
  if (kind === 'Array') return 'array';
  if (kind === 'Json') return 'json';
  return 'string';
}

function controlWidgetName(kind: string): string {
  if (kind === 'Number') return 'number';
  if (kind === 'Bool') return 'checkbox';
  if (kind === 'Enum') return 'select';
  if (kind === 'Array') return 'array';
  if (kind === 'Json') return 'json';
  return 'text';
}

interface SocketFieldItem {
  direction: 'input' | 'output';
  port: PortView;
  field: PortFieldView;
}

function groupSocketFields(fields: SocketFieldItem[]): Array<[string, SocketFieldItem[]]> {
  const grouped = new Map<string, SocketFieldItem[]>();
  fields.forEach((item) => {
    const group = item.field.group || 'General';
    grouped.set(group, [...(grouped.get(group) ?? []), item]);
  });
  return [...grouped.entries()];
}

function controlSpecForField(field: PortFieldView) {
  if (field.enumValues && field.enumValues.length > 0) {
    return { manifestNodeId: 'Builtin.Value.Enum', label: `${field.label} Enum` };
  }
  if (field.widget === 'checkbox' || field.type === 'bool') {
    return { manifestNodeId: 'Builtin.Value.Bool', label: `${field.label} Bool` };
  }
  if (field.widget === 'number' || field.type === 'float64' || field.type === 'int64') {
    return { manifestNodeId: 'Builtin.Value.Number', label: `${field.label} Number` };
  }
  if (field.widget === 'array' || field.type.startsWith('array') || field.type.includes('tensor')) {
    return { manifestNodeId: 'Builtin.Value.Array', label: `${field.label} Array` };
  }
  if (field.widget === 'json' || field.widget === 'object' || field.type === 'json') {
    return { manifestNodeId: 'Builtin.Value.Json', label: `${field.label} JSON` };
  }
  if (field.widget === 'file' || field.type.includes('path')) {
    return { manifestNodeId: 'Builtin.Value.FilePath', label: `${field.label} Path` };
  }
  return { manifestNodeId: 'Builtin.Value.String', label: `${field.label} String` };
}

function controlPayloadForField(
  field: PortFieldView,
  manifestNodeId: string,
): Record<string, unknown> {
  const parsedDefault = parseDefaultValue(field);
  if (manifestNodeId === 'Builtin.Value.Enum') {
    const value = typeof parsedDefault === 'string' && parsedDefault
      ? parsedDefault
      : field.enumValues?.[0] ?? '';
    return { value, options: field.enumValues ?? [] };
  }
  if (manifestNodeId === 'Builtin.Value.Number') {
    const value = Number(parsedDefault);
    return { value: Number.isFinite(value) ? value : 0 };
  }
  if (manifestNodeId === 'Builtin.Value.Bool') {
    return { value: Boolean(parsedDefault) };
  }
  if (manifestNodeId === 'Builtin.Value.Array') {
    return { value: Array.isArray(parsedDefault) ? parsedDefault : [] };
  }
  if (manifestNodeId === 'Builtin.Value.Json') {
    return { value: parsedDefault === '' ? {} : parsedDefault };
  }
  return { value: parsedDefault ?? '' };
}

function sinkSpecForField(field: PortFieldView, sinkKind: 'save' | 'plot') {
  if (sinkKind === 'plot') {
    return {
      manifestNodeId: 'Builtin.Sink.PlotPreview',
      label: 'Plot Preview',
      inputPinId: 'data' as const,
      dataKind: 'plot-preview' as const,
      idPrefix: 'plot',
      defaultPayload: { path: `${sanitizeId(field.id)}.preview.json` },
    };
  }
  const artifactLike = field.id.toLowerCase().includes('artifact') || field.type.toLowerCase().includes('artifact');
  if (artifactLike) {
    return {
      manifestNodeId: 'Builtin.Sink.SaveArtifact',
      label: 'Save Artifact',
      inputPinId: 'artifact' as const,
      dataKind: 'save-artifact' as const,
      idPrefix: 'save-artifact',
      defaultPayload: { path: `${sanitizeId(field.id)}.artifact.json` },
    };
  }
  return {
    manifestNodeId: 'Builtin.Sink.SaveJson',
    label: 'Save JSON',
    inputPinId: 'data' as const,
    dataKind: 'save-json' as const,
    idPrefix: 'save-json',
    defaultPayload: { path: `${sanitizeId(field.id)}.json` },
  };
}

function builtinValueControlGraphNode(
  id: string,
  label: string,
  manifestNodeId: string,
  position: { x: number; y: number },
) {
  return {
    id,
    manifest_node_id: manifestNodeId,
    display_name: label,
    plugin_id: 'openocean.builtin',
    plugin_version: '0.7.0',
    abi_version: 'm07',
    contract_version: 1,
    inputs: [],
    outputs: [graphPin('value', 'output', 'BuiltinValue', 'builtin.value')],
    metadata: graphNodeMetadata(position),
  };
}

function builtinSinkGraphNode(
  id: string,
  label: string,
  manifestNodeId: string,
  inputPinId: 'data' | 'artifact',
  position: { x: number; y: number },
) {
  return {
    id,
    manifest_node_id: manifestNodeId,
    display_name: label,
    plugin_id: 'openocean.builtin',
    plugin_version: '0.7.0',
    abi_version: 'm07',
    contract_version: 1,
    inputs: [graphPin(inputPinId, 'input', 'BuiltinValue', 'builtin.value')],
    outputs: [graphPin('summary', 'output', 'BuiltinSinkSummary', 'builtin.sink_summary')],
    metadata: graphNodeMetadata(position),
  };
}

function graphPin(id: string, direction: 'input' | 'output', schemaId: string, typeId: string) {
  return {
    id,
    display_name: id,
    direction,
    kind: 'data',
    schema_id: schemaId,
    contract_version: 1,
    type_id: typeId,
  };
}

function graphNodeMetadata(position: { x: number; y: number }) {
  return {
    position_x: position.x,
    position_y: position.y,
    comment: '',
    ui: {},
  };
}

function fieldBindingEdge(
  id: string,
  sourceNodeId: string,
  sourcePinId: string,
  targetNodeId: string,
  targetPinId: string,
  sourceField: string,
  targetField: string,
) {
  return {
    id,
    from_node_id: sourceNodeId,
    from_pin_id: sourcePinId,
    to_node_id: targetNodeId,
    to_pin_id: targetPinId,
    kind: 'data',
    field_bindings: [
      {
        target_field: targetField,
        source: {
          type: 'upstream_field',
          node_id: sourceNodeId,
          field_path: sourceField,
          value: '',
          parameter_name: '',
        },
        mapping: [],
      },
    ],
  };
}

function uniqueNodeId(base: string, nodes: Node[]): string {
  const ids = new Set(nodes.map((node) => node.id));
  if (!ids.has(base)) return base;
  for (let index = 2; index < 1000; index += 1) {
    const candidate = `${base}-${index}`;
    if (!ids.has(candidate)) return candidate;
  }
  return `${base}-${Date.now()}`;
}

function sanitizeId(value: string): string {
  return value.replace(/[^a-zA-Z0-9_-]+/g, '_').replace(/^_+|_+$/g, '') || 'field';
}

function parseDefaultValue(field: PortFieldView): unknown {
  if (field.defaultValue === undefined) return '';
  try {
    return JSON.parse(field.defaultValue);
  } catch {
    return field.defaultValue;
  }
}

function normalizeFieldInput(field: PortFieldView, rawValue: unknown): unknown {
  if (field.widget === 'checkbox' || field.type === 'bool') return Boolean(rawValue);
  if (field.widget === 'number' || field.type === 'float64' || field.type === 'int64') {
    const parsed = Number(rawValue);
    return Number.isFinite(parsed) ? parsed : rawValue;
  }
  if (field.widget === 'json' || field.widget === 'array' || field.widget === 'object') {
    if (typeof rawValue !== 'string') return rawValue;
    try {
      return JSON.parse(rawValue);
    } catch {
      return rawValue;
    }
  }
  return rawValue;
}

function setPathValue(payload: Record<string, unknown>, path: string, value: unknown) {
  const parts = path.split('.').filter(Boolean);
  if (parts.length === 0) return;
  let cursor: Record<string, unknown> = payload;
  parts.slice(0, -1).forEach((part) => {
    const existing = cursor[part];
    if (!existing || typeof existing !== 'object' || Array.isArray(existing)) {
      cursor[part] = {};
    }
    cursor = cursor[part] as Record<string, unknown>;
  });
  cursor[parts[parts.length - 1]] = value;
}

function getPathValue(payload: Record<string, unknown>, path: string): unknown {
  const parts = path.split('.').filter(Boolean);
  let cursor: unknown = payload;
  for (const part of parts) {
    if (!cursor || typeof cursor !== 'object' || Array.isArray(cursor)) return '';
    cursor = (cursor as Record<string, unknown>)[part];
  }
  return cursor ?? '';
}

function formatInputValue(value: unknown): string {
  if (value === undefined || value === null) return '';
  if (typeof value === 'object') return JSON.stringify(value);
  return String(value);
}

function groupEditorFields(fields: PortFieldView[]): Array<[string, PortFieldView[]]> {
  const grouped = new Map<string, PortFieldView[]>();
  fields.forEach((field) => {
    const group = field.group || 'General';
    grouped.set(group, [...(grouped.get(group) ?? []), field]);
  });
  return [...grouped.entries()];
}

function parseFieldHandle(handle?: string | null) {
  if (!handle) return null;
  const [pin, ...fieldParts] = handle.split('::');
  const field = fieldParts.join('::');
  if (!pin || !field) return null;
  return { pin, field };
}

function artifactPreview(
  mode: 'log' | 'snapshot' | 'report',
  snapshot: FileContentResponse | null,
  report: FileContentResponse | null,
  operationLog: string[],
) {
  if (mode === 'snapshot') {
    return snapshot?.content.slice(0, 1200) ?? 'Snapshot is not loaded yet.';
  }
  if (mode === 'report') {
    return report?.content.slice(0, 1200) ?? 'Report is not loaded yet.';
  }
  return operationLog.join('\n') || 'Run the OOB sample to inspect artifacts.';
}
