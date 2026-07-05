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
  createSocketControl,
  createSocketSink,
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
  uploadPlugin,
  validateGraph,
  type EventsResponse,
  type FileContentResponse,
  type OpenOceanGraphNode,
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
  const [selectedPluginId, setSelectedPluginId] = useState(bellhopPluginId);
  const [selectedPluginVersion, setSelectedPluginVersion] = useState(bellhopPluginVersion);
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
    (item) => item.plugin_id === selectedPluginId && item.plugin_version === selectedPluginVersion,
  ) ?? pluginsQuery.data?.packages[0];

  useEffect(() => {
    if (!selectedPlugin) return;
    if (selectedPlugin.plugin_id === selectedPluginId && selectedPlugin.plugin_version === selectedPluginVersion) {
      return;
    }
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
    onSuccess: (session) => appendLog(`session ready ${session.session_id}`),
    onError: appendError,
  });

  const loadSampleMutation = useMutation({
    mutationFn: async () => {
      const pluginId = selectedPlugin?.plugin_id ?? selectedPluginId;
      const pluginVersion = selectedPlugin?.plugin_version ?? selectedPluginVersion;
      await loadInstalledSample(sessionId, pluginId, pluginVersion);
      const [graphResponse, inspected] = await Promise.all([
        getGraph(sessionId),
        inspectPlugin(pluginId, pluginVersion),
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
      const operations: Array<Record<string, unknown>> = [
        {
          kind: 'add_node',
          node: graphNode,
        },
      ];
      if (inspected.sample_payload_json && Object.keys(inspected.sample_payload_json).length > 0) {
        operations.push({
          kind: 'set_node_payload_json',
          node_id: graphNode.id,
          payload_json: JSON.stringify(inspected.sample_payload_json),
        });
      }
      await applyGraphPatch(sessionId, operations);
      const graphResponse = await getGraph(sessionId);
      return { graphResponse, inspected, graphNodeId: graphNode.id };
    },
    onSuccess: ({ graphResponse, inspected, graphNodeId }) => {
      const nextMetadata = {
        ...pluginMetadata,
        [pluginKey(inspected.plugin_id, inspected.plugin_version)]: inspected,
      };
      setPluginMetadata(nextMetadata);
      const converted = graphToReactFlow(graphResponse.graph_json, { pluginMetadata: nextMetadata });
      setNodes(converted.nodes);
      setEdges(converted.edges);
      setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes, inspected.sample_payload_json));
      setSelectedNodeId(graphNodeId);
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
    mutationFn: () =>
      startRun(sessionId, `ui-manual-${Date.now()}`, 'OpenOcean Studio manual blueprint'),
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
      setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes));
      setSelectedNodeId(mutation.created_node_id ?? nodeId);
      appendLog(`control linked ${mutation.created_node_id ?? 'control'} -> ${field.id}`);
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
      setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes));
      setSelectedNodeId(mutation.created_node_id ?? nodeId);
      appendLog(`sink linked ${field.id} -> ${mutation.created_node_id ?? 'sink'}`);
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
        let pluginId = selectedPlugin?.plugin_id ?? selectedPluginId;
        let pluginVersion = selectedPlugin?.plugin_version ?? selectedPluginVersion;
        const hasSelected = currentPlugins.packages.some(
          (item) => item.plugin_id === pluginId && item.plugin_version === pluginVersion,
        );
        if (hasSelected) {
          appendLog(`plugin already installed ${pluginId}@${pluginVersion}`);
        } else {
          const installed = await installPlugin(apkgPath);
          pluginId = installed.plugin_id;
          pluginVersion = installed.plugin_version;
          setSelectedPluginId(pluginId);
          setSelectedPluginVersion(pluginVersion);
          appendLog(`installed ${installed.plugin_id}@${installed.plugin_version}`);
          await pluginsQuery.refetch();
        }

        const session = await createSession(freshSession);
        appendLog(`session ready ${session.session_id}`);
        await loadInstalledSample(freshSession, pluginId, pluginVersion);
        const [graphResponse, inspected] = await Promise.all([
          getGraph(freshSession),
          inspectPlugin(pluginId, pluginVersion),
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
        setNodePayloadDrafts(payloadDraftsForNodes(converted.nodes, inspected.sample_payload_json));
        appendLog(`loaded sample graph ${graphResponse.graph_json.id}`);

        const validated = await validateGraph(freshSession);
        appendLog(`validate ${validated.ok ? 'ok' : 'failed'}`);
        if (!validated.ok) return;
        const started = await startRun(
          freshSession,
          `ui-manual-${Date.now()}`,
          `OpenOcean Studio ${pluginId}`,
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
    uploadMutation.isPending ||
    sessionMutation.isPending ||
    loadSampleMutation.isPending ||
    addPluginNodeMutation.isPending ||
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
          <div className="library-heading">Plugin Blueprint</div>
          <div className="form-stack">
            <label>
              <span>.apkg path</span>
              <input value={apkgPath} onChange={(event) => setApkgPath(event.target.value)} />
            </label>
            <label>
              <span>Upload .apkg directory</span>
              <input
                type="file"
                multiple
                {...{ webkitdirectory: '' }}
                onChange={(event) => {
                  if (event.currentTarget.files && event.currentTarget.files.length > 0) {
                    uploadMutation.mutate(event.currentTarget.files);
                  }
                }}
              />
            </label>
            <label>
              <span>Installed plugin</span>
              <select
                value={`${selectedPluginId}@${selectedPluginVersion}`}
                onChange={(event) => {
                  const [pluginId, ...versionParts] = event.target.value.split('@');
                  setSelectedPluginId(pluginId);
                  setSelectedPluginVersion(versionParts.join('@'));
                }}
              >
                {(pluginsQuery.data?.packages ?? []).map((plugin) => (
                  <option
                    value={`${plugin.plugin_id}@${plugin.plugin_version}`}
                    key={`${plugin.plugin_id}@${plugin.plugin_version}`}
                  >
                    {plugin.plugin_id}@{plugin.plugin_version}
                  </option>
                ))}
              </select>
            </label>
            <label>
              <span>Session</span>
              <input value={sessionId} onChange={(event) => setSessionId(event.target.value)} />
            </label>
            <button type="button" onClick={() => installMutation.mutate()} disabled={installMutation.isPending}>
              Install Path
            </button>
            <button type="button" onClick={() => sessionMutation.mutate()} disabled={sessionMutation.isPending}>
              Create Session
            </button>
            <button type="button" onClick={() => loadSampleMutation.mutate()} disabled={loadSampleMutation.isPending}>
              Load Selected Sample
            </button>
            <button
              type="button"
              onClick={() => addPluginNodeMutation.mutate()}
              disabled={addPluginNodeMutation.isPending || graphEditDisabled}
            >
              Add Selected Plugin Node
            </button>
            <button type="button" onClick={() => validateMutation.mutate()} disabled={validateMutation.isPending}>
              Validate Graph
            </button>
            <button className="primary-wide" type="button" onClick={runAll} disabled={isBusy}>
              Install + Run Selected
            </button>
          </div>
          <section className="panel-section">
            <div className="section-title">Installed</div>
            <div className="plugin-card">
              <strong>{selectedPlugin ? selectedPlugin.plugin_id : 'no plugin selected'}</strong>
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

function pluginNodeFromInspect(inspected: PluginInspectResponse): OpenOceanGraphNode {
  const manifestNode = inspected.manifest_json.nodes?.[0];
  if (!manifestNode?.id) {
    throw new Error('selected plugin does not declare a runnable node');
  }
  const nodeId = `plugin_${sanitizeId(inspected.plugin_id)}_${Date.now()}`;
  return {
    id: nodeId,
    manifest_node_id: manifestNode.id,
    display_name: manifestNode.display_name ?? manifestNode.id,
    plugin_id: inspected.plugin_id,
    plugin_version: inspected.plugin_version,
    abi_version: String(inspected.manifest_json.abi_version ?? inspected.package_json.abi_version ?? ''),
    contract_version: 1,
    input_mode: 'memory',
    streaming_mode: 'none',
    metadata: {
      position_x: 120 + Math.floor(Math.random() * 120),
      position_y: 120 + Math.floor(Math.random() * 120),
      comment: 'OpenOcean Studio manually added plugin node.',
      ui: {},
    },
    inputs: (manifestNode.input_schemas ?? []).map((schemaId, index) => graphPort('input', schemaId, index)),
    outputs: (manifestNode.output_schemas ?? []).map((schemaId, index) => graphPort('output', schemaId, index)),
  };
}

function graphPort(direction: 'input' | 'output', schemaId: string, index: number) {
  const id = index === 0 ? direction : `${direction}_${index + 1}`;
  const label = index === 0 ? capitalize(direction) : `${capitalize(direction)} ${index + 1}`;
  return {
    id,
    display_name: label,
    direction,
    kind: 'data',
    schema_id: schemaId,
    contract_version: 1,
    type_id: `${schemaId}.payload`,
  };
}

function capitalize(value: string) {
  return `${value.slice(0, 1).toUpperCase()}${value.slice(1)}`;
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

function payloadDraftsForNodes(
  nodes: Array<{ id: string; data: unknown }>,
  samplePayload: Record<string, unknown> = {},
) {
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
    drafts[node.id] = Object.keys(samplePayload).length > 0
      ? structuredClone(samplePayload)
      : defaultPayloadForNode(data);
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

function controlKindForField(field: PortFieldView) {
  if (field.enumValues && field.enumValues.length > 0) {
    return 'enum';
  }
  if (field.widget === 'checkbox' || field.type === 'bool') {
    return 'bool';
  }
  if (field.widget === 'number' || field.type === 'float64' || field.type === 'int64') {
    return 'number';
  }
  if (field.widget === 'array' || field.type.startsWith('array') || field.type.includes('tensor')) {
    return 'array';
  }
  if (field.widget === 'json' || field.widget === 'object' || field.type === 'json') {
    return 'json';
  }
  if (field.widget === 'file' || field.type.includes('path')) {
    return 'file_path';
  }
  return 'string';
}

function sinkKindForField(field: PortFieldView, sinkKind: 'save' | 'plot'): 'save_json' | 'save_artifact' | 'plot_preview' {
  if (sinkKind === 'plot') return 'plot_preview';
  const artifactLike = field.id.toLowerCase().includes('artifact') || field.type.toLowerCase().includes('artifact');
  return artifactLike ? 'save_artifact' : 'save_json';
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
