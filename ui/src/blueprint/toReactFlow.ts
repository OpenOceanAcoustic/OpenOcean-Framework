import type { Edge, Node } from '@xyflow/react';
import type {
  OpenOceanGraph,
  OpenOceanGraphNode,
  OpenOceanGraphPort,
  PluginInspectResponse,
  PluginPayloadField,
} from '../api/client';
import type { PluginNodeData, PortFieldView, PortView } from '../components/PluginNode';
import type { SinkNodeData } from '../components/SinkNode';
import type { ValueControlNodeData } from '../components/ValueControlNode';

export interface GraphToReactFlowOptions {
  pluginMetadata?: Record<string, PluginInspectResponse>;
  payloadDrafts?: Record<string, Record<string, unknown>>;
}

export function graphToReactFlow(
  graph: OpenOceanGraph,
  options: GraphToReactFlowOptions = {},
): { nodes: Node[]; edges: Edge[] } {
  const graphNodes = graph.nodes ?? [];
  const nodes: Node[] = graphNodes.map((node, index) => {
    const payload = options.payloadDrafts?.[node.id] ?? {};
    const base = {
      id: node.id,
      position: {
        x: Number(node.metadata?.position_x ?? 80 + (index % 3) * 390),
        y: Number(node.metadata?.position_y ?? 100 + Math.floor(index / 3) * 260),
      },
    };
    if (isValueControl(node)) {
      return {
        ...base,
        type: 'valueControlNode',
        data: valueControlNodeData(node, payload) as unknown as Record<string, unknown>,
      };
    }
    if (isSink(node)) {
      return {
        ...base,
        type: 'sinkNode',
        data: sinkNodeData(node, payload) as unknown as Record<string, unknown>,
      };
    }
    return {
      ...base,
      type: 'pluginNode',
      data: pluginNodeData(node, options.pluginMetadata) as unknown as Record<string, unknown>,
    };
  });

  const edges: Edge[] = [];
  (graph.edges ?? []).forEach((edge, index) => {
    const source = String(edge.from_node_id ?? edge.source_node ?? edge.source ?? '');
    const target = String(edge.to_node_id ?? edge.target_node ?? edge.target ?? '');
    if (!source || !target) return;
    const sourcePin = String(edge.from_pin_id ?? edge.source_pin ?? '');
    const targetPin = String(edge.to_pin_id ?? edge.target_pin ?? '');
    const fieldBinding = Array.isArray(edge.field_bindings) ? edge.field_bindings[0] as FieldBindingLike : undefined;
    const sourceField = fieldBinding?.source?.field_path;
    const targetField = fieldBinding?.target_field;
    edges.push({
      id: edge.id || `${source}-${target}-${index}`,
      source,
      target,
      sourceHandle: sourcePin && sourceField ? `${sourcePin}::${sourceField}` : sourcePin || undefined,
      targetHandle: targetPin && targetField ? `${targetPin}::${targetField}` : targetPin || undefined,
      label: sourceField && targetField
        ? `${sourceField} -> ${targetField}`
        : sourcePin && targetPin ? `${sourcePin} -> ${targetPin}` : undefined,
      animated: Boolean(edge.field_bindings && edge.field_bindings.length > 0),
    });
  });

  return {
    nodes: nodes.length > 0 ? nodes : fallbackNodes(graph),
    edges,
  };
}

interface FieldBindingLike {
  target_field?: string;
  source?: {
    field_path?: string;
  };
}

function fallbackNodes(graph: OpenOceanGraph): Node[] {
  return [
    {
      id: graph.id || 'empty-graph',
      position: { x: 120, y: 120 },
      data: { label: graph.metadata?.name ?? graph.id ?? 'Empty Graph' },
    },
  ];
}

function pluginNodeData(
  node: OpenOceanGraphNode,
  pluginMetadata?: Record<string, PluginInspectResponse>,
): PluginNodeData {
  const metadata = node.plugin_id && node.plugin_version
    ? pluginMetadata?.[pluginKey(node.plugin_id, node.plugin_version)]
    : undefined;
  const manifestNode = metadata?.manifest_json.nodes?.find((item) => item.id === node.manifest_node_id);
  return {
    label: node.display_name ?? manifestNode?.display_name ?? node.kind ?? node.executor_kind ?? node.id,
    nodeId: node.id,
    manifestNodeId: node.manifest_node_id,
    pluginId: node.plugin_id,
    pluginVersion: node.plugin_version,
    inputs: portsWithFields(node.inputs ?? [], metadata),
    outputs: portsWithFields(node.outputs ?? [], metadata),
  };
}

function isValueControl(node: OpenOceanGraphNode): boolean {
  return String(node.manifest_node_id ?? '').startsWith('Builtin.Value.');
}

function isSink(node: OpenOceanGraphNode): boolean {
  return String(node.manifest_node_id ?? '').startsWith('Builtin.Sink.');
}

function valueControlNodeData(
  node: OpenOceanGraphNode,
  payload: Record<string, unknown>,
): ValueControlNodeData {
  return {
    label: node.display_name ?? String(node.manifest_node_id ?? node.id),
    nodeId: node.id,
    manifestNodeId: String(node.manifest_node_id ?? ''),
    valueKind: String(node.manifest_node_id ?? 'Builtin.Value').replace('Builtin.Value.', ''),
    value: payload.value,
  };
}

function sinkNodeData(
  node: OpenOceanGraphNode,
  payload: Record<string, unknown>,
): SinkNodeData {
  const manifestNodeId = String(node.manifest_node_id ?? '');
  const sinkKind = manifestNodeId === 'Builtin.Sink.PlotPreview'
    ? 'plot-preview'
    : manifestNodeId === 'Builtin.Sink.SaveArtifact'
      ? 'save-artifact'
      : 'save-json';
  return {
    label: node.display_name ?? manifestNodeId,
    nodeId: node.id,
    manifestNodeId,
    sinkKind,
    inputPinId: sinkKind === 'save-artifact' ? 'artifact' : 'data',
    path: typeof payload.path === 'string' ? payload.path : undefined,
  };
}

function portsWithFields(
  ports: OpenOceanGraphPort[],
  metadata?: PluginInspectResponse,
): PortView[] {
  return ports.map((port) => ({
    id: port.id,
    label: port.display_name ?? port.id,
    schemaId: port.schema_id ?? port.type_id ?? 'unknown schema',
    fields: fieldsForSchema(metadata, port.schema_id),
  }));
}

function fieldsForSchema(
  metadata: PluginInspectResponse | undefined,
  schemaId: string | undefined,
): PortFieldView[] {
  if (!metadata || !schemaId) return [];
  const iface = metadata.interfaces.find((item) => item.schema_id === schemaId);
  const editorFields = iface?.editor_payload.fields;
  const canonicalFields = iface?.interface_json.canonical_schema?.fields;
  return normalizeFields(editorFields ?? canonicalFields ?? []);
}

function normalizeFields(fields: PluginPayloadField[]): PortFieldView[] {
  return [...fields]
    .sort((left, right) => (left.display_order ?? 9999) - (right.display_order ?? 9999))
    .map((field) => ({
      id: field.id,
      label: field.display_name ?? field.id,
      type: field.type ?? 'unknown',
      required: Boolean(field.required),
      defaultValue: field.default_value,
      unit: field.unit,
      group: field.editor?.group ?? 'General',
      visibility: field.editor?.visibility ?? 'normal',
      widget: field.editor?.widget ?? defaultWidgetForType(field.type),
      connectable: field.editor?.connectable ?? true,
      enumValues: field.enum_values,
      description: field.description,
    }));
}

function defaultWidgetForType(type?: string) {
  if (type === 'float64' || type === 'int64') return 'number';
  if (type === 'bool') return 'checkbox';
  if (type === 'json' || type === 'array_float64' || type === 'tensor_float64') return 'json';
  return 'text';
}

export function pluginKey(pluginId: string, pluginVersion: string): string {
  return `${pluginId}@${pluginVersion}`;
}
