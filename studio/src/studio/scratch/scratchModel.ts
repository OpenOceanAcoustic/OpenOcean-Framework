import type { Edge, Node } from '@xyflow/react';

import type { FileContentResponse, StructuredContentResponse, OpenOceanGraphNode, PluginInspectResponse, RunResponse } from '../../api/client';
import { sanitizeId } from '../../blueprint/schemaInterpreter';
import type { PluginNodeData, PortFieldView } from '../../components/PluginNode';
import type { SinkNodeData } from '../../components/SinkNode';
import type { ValueControlNodeData } from '../../components/ValueControlNode';
import type { FlowNodeData } from '../../components/FlowNode';
import type { NodeRuntimeStateMap } from '../runtimeStatus';
import type { StudioTraceEvent } from '../studioState';

export interface SnapshotSummary {
  graphId: string;
  outcome: string;
  outputs: Array<{ id: string; schemaId: string; sizeBytes: number; digest: string; preview?: boolean }>;
}

export function shortPath(path?: string) {
  if (!path) return 'none';
  const normalized = path.replaceAll('\\', '/');
  return normalized.split('/').slice(-3).join('/');
}

export function runConsoleMessages(run?: RunResponse): string[] {
  if (!run || !isRecord(run.result)) return [];
  const nested = isRecord(run.result.result) ? run.result.result : run.result;
  const diagnostics = Array.isArray(nested.diagnostics) ? nested.diagnostics : [];
  const messages: string[] = [];
  for (const value of diagnostics) {
    if (messages.length >= 64 || !isRecord(value)) break;
    const message = stringValue(value.message);
    if (!message) continue;
    const severity = stringValue(value.severity) ?? 'info';
    const nodeId = stringValue(value.node_id);
    const pinId = stringValue(value.pin_id);
    const fieldPath = stringValue(value.field_path);
    messages.push(
      `[${severity}]${nodeId ? ` [${nodeId}]` : ''}${pinId ? ` [${pinId}]` : ''}`
      + `${fieldPath ? ` [${fieldPath}]` : ''} ${message.slice(0, 4096)}`,
    );
  }
  return messages;
}

export function pluginNodeFromInspect(inspected: PluginInspectResponse): OpenOceanGraphNode {
  const manifestNode = inspected.manifest_json.nodes?.[0];
  if (!manifestNode?.id) throw new Error('selected plugin does not declare a runnable node');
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

export function parseSnapshotSummary(data?: Record<string, unknown>): SnapshotSummary | null {
  if (!data) return null;
  try {
    const snapshot = data as {
      metadata?: { graph_id?: string; outcome?: string };
      outputs?: Array<{ id?: string; schema_id?: string; size_bytes?: number; digest?: string; artifact_uri?: string; content_type?: string }>;
    };
    return {
      graphId: snapshot.metadata?.graph_id ?? 'unknown graph',
      outcome: snapshot.metadata?.outcome ?? 'unknown',
      outputs: (snapshot.outputs ?? []).map((output, index) => ({
        id: output.id ?? `output.${index}`,
        schemaId: output.schema_id ?? 'unknown schema',
        sizeBytes: output.size_bytes ?? 0,
        digest: output.digest ?? 'no digest',
        preview: output.content_type === 'application/vnd.openocean.scalar-grid+json' &&
          /^openocean-preview:\/\/sha256\/[0-9a-f]{64}$/.test(output.artifact_uri ?? ''),
      })),
    };
  } catch {
    return null;
  }
}

export function enrichNodeData(
  node: Node,
  payload: Record<string, unknown>,
  connectedHandles: Set<string>,
  disabled: boolean,
  runtimeStates: NodeRuntimeStateMap,
  onFieldValueChange: (nodeId: string, pinId: string, field: PortFieldView, value: unknown) => void,
  onDelete: (nodeId: string) => void,
  onOpenComposite?: (nodeId: string) => void,
): Node {
  const runtimeStatus = runtimeStates[node.id] ?? 'idle';
  const className = [typeof node.className === 'string' ? node.className : '', `runtime-node-${runtimeStatus}`]
    .filter(Boolean)
    .join(' ');
  if (node.type === 'pluginNode') {
    const data = node.data as unknown as PluginNodeData;
    return {
      ...node,
      className,
      data: { ...data, disabled, deleteDisabled: disabled, runtimeStatus, payload, connectedHandles: [...connectedHandles], onFieldValueChange, onDelete, onOpenComposite } as unknown as Record<string, unknown>,
    };
  }
  if (node.type === 'valueControlNode') {
    const data = node.data as unknown as ValueControlNodeData;
    return { ...node, className, data: { ...data, value: payload.value, runtimeStatus, deleteDisabled: disabled, onDelete } as unknown as Record<string, unknown> };
  }
  if (node.type === 'sinkNode') {
    const data = node.data as unknown as SinkNodeData;
    return {
      ...node,
      className,
      data: { ...data, path: typeof payload.path === 'string' ? payload.path : data.path, runtimeStatus, deleteDisabled: disabled, onDelete } as unknown as Record<string, unknown>,
    };
  }
  if (node.type === 'flowNode') {
    const data = node.data as unknown as FlowNodeData;
    return {
      ...node,
      className,
      data: {
        ...data,
        payload,
        connectedHandles: [...connectedHandles],
        disabled,
        deleteDisabled: disabled,
        runtimeStatus,
        onFieldValueChange,
        onDelete,
      } as unknown as Record<string, unknown>,
    };
  }
  return { ...node, className };
}

export function handlesFromEdges(edges: Edge[]): Map<string, Set<string>> {
  const handlesByNode = new Map<string, Set<string>>();
  const add = (nodeId: string, handleId: string | null | undefined) => {
    if (!handleId) return;
    const handles = handlesByNode.get(nodeId) ?? new Set<string>();
    handles.add(String(handleId));
    handlesByNode.set(nodeId, handles);
  };
  edges.forEach((edge) => {
    add(edge.source, edge.sourceHandle);
    add(edge.target, edge.targetHandle);
  });
  return handlesByNode;
}

export function artifactPreview(
  mode: 'log' | 'snapshot' | 'report',
  snapshot: StructuredContentResponse | null,
  report: FileContentResponse | null,
  operationLog: string[],
) {
  if (mode === 'snapshot') return (snapshot ? JSON.stringify(snapshot.data, null, 2).slice(0, 4000) : undefined) ?? 'Snapshot is not loaded yet.';
  if (mode === 'report') return report?.content.slice(0, 4000) ?? 'Report is not loaded yet.';
  return operationLog.join('\n') || '运行已安装插件蓝图后可在此查看输出事实。';
}

export function toTraceEvents(events: Array<Record<string, unknown>>): StudioTraceEvent[] {
  return events.map((event, index) => {
    const attributes = isRecord(event.attributes) ? event.attributes : {};
    return {
      sequence: numberValue(event.sequence) ?? numberValue(attributes.sequence) ?? index,
      channel: stringValue(event.channel) ?? stringValue(attributes.channel) ?? channelFromEvent(event),
      name: stringValue(event.event_name) ?? stringValue(event.type) ?? stringValue(event.name) ?? 'runtime.event',
      nodeId: stringValue(event.node_id) ?? stringValue(attributes.node_id),
      relativeTimeNs: numberValue(event.relative_time_ns) ?? numberValue(attributes.relative_time_ns),
      attributes,
    };
  });
}

function graphPort(direction: 'input' | 'output', schemaId: string, index: number) {
  const id = index === 0 ? direction : `${direction}_${index + 1}`;
  const label = index === 0 ? capitalize(direction) : `${capitalize(direction)} ${index + 1}`;
  return { id, display_name: label, direction, kind: 'data', schema_id: schemaId, contract_version: 1, type_id: `${schemaId}.payload` };
}

function capitalize(value: string) {
  return `${value.slice(0, 1).toUpperCase()}${value.slice(1)}`;
}

function channelFromEvent(event: Record<string, unknown>): string {
  const value = `${stringValue(event.event_name) ?? ''} ${stringValue(event.type) ?? ''}`.toLowerCase();
  if (value.includes('cache')) return 'cache';
  if (value.includes('debug')) return 'debug';
  if (value.includes('process') || value.includes('worker')) return 'process';
  if (value.includes('artifact')) return 'artifact';
  if (value.includes('scheduler') || value.includes('simulation')) return 'scheduler';
  if (value.includes('diagnostic') || value.includes('error') || value.includes('fail')) return 'diagnostic';
  return 'runtime';
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function stringValue(value: unknown): string | undefined {
  return typeof value === 'string' && value.length > 0 ? value : undefined;
}

function numberValue(value: unknown): number | undefined {
  return typeof value === 'number' && Number.isFinite(value) ? value : undefined;
}
