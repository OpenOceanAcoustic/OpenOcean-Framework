import type { Edge, Node } from '@xyflow/react';
import type {
  BlueprintNodeTemplate,
  BlueprintSocketDescriptor,
  OpenOceanGraph,
  OpenOceanGraphNode,
  OpenOceanGraphPort,
  PluginInspectResponse,
} from '../api/client';
import { fieldsForSchema, groupsForSchema, pluginKey } from './schemaInterpreter';
import type { PluginNodeData, PortView } from '../components/PluginNode';
import type { SinkNodeData } from '../components/SinkNode';
import type { ValueControlNodeData } from '../components/ValueControlNode';
import type { FlowNodeData } from '../components/FlowNode';

export interface GraphToReactFlowOptions {
  pluginMetadata?: Record<string, PluginInspectResponse>;
  payloadDrafts?: Record<string, Record<string, unknown>>;
  nodeTemplates?: BlueprintNodeTemplate[];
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
    const template = templateForNode(node, options.nodeTemplates);
    if (template?.category === 'flow') {
      return {
        ...base,
        type: 'flowNode',
        data: {
          label: template.display_name,
          nodeId: node.id,
          flowNodeKind: template.flow_node_kind ?? '',
          sockets: template.sockets,
          authoringMetadata: node.metadata ?? {},
        } as unknown as Record<string, unknown>,
      };
    }
    if (isValueControl(node)) {
      return {
        ...base,
        type: 'valueControlNode',
        data: { ...valueControlNodeData(node, payload), authoringMetadata: node.metadata ?? {} } as unknown as Record<string, unknown>,
      };
    }
    if (isSink(node)) {
      return {
        ...base,
        type: 'sinkNode',
        data: { ...sinkNodeData(node, payload), authoringMetadata: node.metadata ?? {} } as unknown as Record<string, unknown>,
      };
    }
    return {
      ...base,
      type: 'pluginNode',
      data: {
        ...pluginNodeData(
          node,
          options.pluginMetadata,
          options.nodeTemplates,
          graph.execution_model === 'hybrid_token',
        ),
        authoringMetadata: node.metadata ?? {},
      } as unknown as Record<string, unknown>,
    };
  });

  const edges: Edge[] = [];
  (graph.edges ?? []).forEach((edge, index) => {
    const source = String(edge.from_node_id ?? edge.source_node ?? edge.source ?? '');
    const target = String(edge.to_node_id ?? edge.target_node ?? edge.target ?? '');
    if (!source || !target) return;
    const sourcePin = String(edge.from_pin_id ?? edge.source_pin ?? '');
    const targetPin = String(edge.to_pin_id ?? edge.target_pin ?? '');
    const backendEdgeId = edge.id || `${source}-${target}-${index}`;
    const bindings = Array.isArray(edge.field_bindings)
      ? edge.field_bindings as FieldBindingLike[]
      : [];
    if (bindings.length === 0) {
      const edgeKind = String(edge.kind ?? 'data');
      edges.push({
        id: backendEdgeId,
        source,
        target,
        sourceHandle: sourcePin || undefined,
        targetHandle: targetPin || undefined,
        label: sourcePin && targetPin ? `${sourcePin} -> ${targetPin}` : undefined,
        className: edgeKind === 'exec' ? 'exec-edge' : undefined,
        animated: edgeKind !== 'exec',
        data: { backendEdgeId, edgeKind },
      });
      return;
    }
    bindings.forEach((fieldBinding, bindingIndex) => {
      const sourceField = fieldBinding.source?.field_path;
      const targetField = fieldBinding.target_field;
      edges.push({
        id: bindings.length === 1 ? backendEdgeId : `${backendEdgeId}::binding::${bindingIndex}`,
        source,
        target,
        sourceHandle: sourcePin && sourceField ? `${sourcePin}::${sourceField}` : sourcePin || undefined,
        targetHandle: targetPin && targetField ? `${targetPin}::${targetField}` : targetPin || undefined,
        label: sourceField && targetField
          ? `${sourceField} -> ${targetField}`
          : sourcePin && targetPin ? `${sourcePin} -> ${targetPin}` : undefined,
        animated: true,
        data: { backendEdgeId },
      });
    });
  });

  return {
    nodes,
    edges,
  };
}

interface FieldBindingLike {
  target_field?: string;
  source?: {
    field_path?: string;
  };
}

function pluginNodeData(
  node: OpenOceanGraphNode,
  pluginMetadata?: Record<string, PluginInspectResponse>,
  nodeTemplates?: BlueprintNodeTemplate[],
  exposeExecSockets = false,
): PluginNodeData {
  const metadata = node.plugin_id && node.plugin_version
    ? pluginMetadata?.[pluginKey(node.plugin_id, node.plugin_version)]
    : undefined;
  const manifestNode = metadata?.manifest_json.nodes?.find((item) => item.id === node.manifest_node_id);
  const template = nodeTemplates?.find((item) =>
    item.plugin_id === node.plugin_id &&
    item.plugin_version === node.plugin_version &&
    item.manifest_node_id === node.manifest_node_id);
  const typeLabel = template?.display_name ?? manifestNode?.display_name ?? node.display_name
    ?? node.kind ?? node.executor_kind ?? node.id;
  const instanceAlias = typeof node.metadata?.ui?.instance_alias === 'string'
    ? node.metadata.ui.instance_alias.trim()
    : '';
  return {
    label: instanceAlias || typeLabel,
    typeLabel,
    instanceAlias,
    pluginDisplayName: template?.plugin_display_name
      || metadata?.manifest_json.name
      || node.plugin_id
      || 'Unknown plugin',
    nodeId: node.id,
    manifestNodeId: node.manifest_node_id,
    pluginId: node.plugin_id,
    pluginVersion: node.plugin_version,
    packageExecutionKind: template?.package_execution_kind,
    inputs: portsWithFields(node.inputs ?? [], metadata, template?.sockets),
    outputs: portsWithFields(node.outputs ?? [], metadata, template?.sockets),
    parameters: [...new Set(template?.sockets.filter(s => s.socket_kind === "parameter").map(s => s.pin_id))]
      .map(id => ({ id, label: "模型选项", schemaId: "", fields: (template?.sockets ?? [])
        .filter(s => s.socket_kind === "parameter" && s.pin_id === id).map(socketField) })),
    execInputs: exposeExecSockets ? template?.sockets.filter((socket) =>
      socket.direction === 'input' && socket.socket_kind === 'exec') : [],
    execOutputs: exposeExecSockets ? template?.sockets.filter((socket) =>
      socket.direction === 'output' && socket.socket_kind === 'exec') : [],
  };
}

function templateForNode(
  node: OpenOceanGraphNode,
  nodeTemplates?: BlueprintNodeTemplate[],
): BlueprintNodeTemplate | undefined {
  return nodeTemplates?.find((item) =>
    item.plugin_id === node.plugin_id &&
    item.plugin_version === node.plugin_version &&
    item.manifest_node_id === node.manifest_node_id);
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
  sockets?: BlueprintSocketDescriptor[],
): PortView[] {
  return ports.filter(port => port.kind !== "exec").map((port) => ({
    id: port.id,
    label: port.display_name ?? port.id,
    schemaId: port.schema_id ?? port.type_id ?? 'unknown schema',
    typeId: port.type_id ?? '',
    wholeObject: sockets?.some(s => s.pin_id === port.id && s.field_path === "" && s.socket_kind === "data"),
    fields: sockets?.some(s => s.pin_id === port.id && s.field_path === "" && s.socket_kind === "data")
      ? sockets.filter(s => s.pin_id === port.id && s.field_path !== "").map(socketField)
      : fieldsForSchema(metadata, port.schema_id),
    groups: groupsForSchema(metadata, port.schema_id),
  }));
}

function socketField(s: BlueprintSocketDescriptor) {
  return { id: s.field_path, label: s.display_name || s.field_path, type: s.value_type,
    required: s.required, defaultValue: s.default_value, unit: s.unit, group: s.group, min: s.min, max: s.max,
    visibility: s.importance, importance: s.importance, widget: s.widget,
    connectable: s.connectable, enumValues: s.enum_values, description: s.description };
}

export { pluginKey };
