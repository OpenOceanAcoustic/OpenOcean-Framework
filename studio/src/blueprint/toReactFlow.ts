import { parameterForms } from './parameterForm';
import { cardParametersForNode } from './cardParameters';
import { fieldPath, legacyFieldPath, SocketHandleRegistry } from './fieldPath';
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
  sessionId?: string;
}

export function graphToReactFlow(
  graph: OpenOceanGraph,
  options: GraphToReactFlowOptions = {},
): { nodes: Node[]; edges: Edge[] } {
  const graphNodes = graph.nodes ?? [];
  const handles = new SocketHandleRegistry();
  const templates = options.nodeTemplates?.map(template => ({ ...template,
    sockets: template.sockets.map(socket => ({ ...socket, path: socket.path ? [...socket.path] : undefined })) }));
  const templateIndex = indexTemplates(templates);
  const nodes: Node[] = graphNodes.map((node, index) => {
    const payload = options.payloadDrafts?.[node.id] ?? {};
    const base = {
      id: node.id,
      position: {
        x: Number(node.metadata?.position_x ?? 80 + (index % 3) * 390),
        y: Number(node.metadata?.position_y ?? 100 + Math.floor(index / 3) * 260),
      },
    };
    const template = templateIndex.get(node);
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
          template,
          graph.execution_model === 'hybrid_token',
        ),
        authoringMetadata: node.metadata ?? {},
      } as unknown as Record<string, unknown>,
    };
  });

  for (const node of nodes) {
    const data = node.data as unknown as PluginNodeData & { sockets?: BlueprintSocketDescriptor[]; inputPinId?: string; outputHandle?: string; inputHandle?: string; summaryHandle?: string; assetSessionId?: string };
    data.handleRegistry = handles;
    data.assetSessionId = options.sessionId;
    for (const port of [...(data.inputs ?? []), ...(data.outputs ?? []), ...(data.parameters ?? [])]) {
      port.handleId = handles.register(port.id, []);
      for (const field of port.fields) {
        field.path = field.path ?? legacyFieldPath(field.id);
        field.handleId = handles.register(port.id, field.path);
      }
    }
    for (const socket of [...(data.execInputs ?? []), ...(data.execOutputs ?? []), ...(data.sockets ?? [])])
      socket.handle_id = handles.register(socket.pin_id, socket.socket_kind === 'exec' ? [] : socket.path ?? legacyFieldPath(socket.field_path));
    data.outputHandle = handles.register('value', ['value']);
    data.inputHandle = handles.register(data.inputPinId ?? 'data', ['value']);
    data.summaryHandle = handles.register('summary', ['summary']);
  }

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
        sourceHandle: sourcePin ? handles.register(sourcePin, []) : undefined,
        targetHandle: targetPin ? handles.register(targetPin, []) : undefined,
        label: sourcePin && targetPin ? `${sourcePin} -> ${targetPin}` : undefined,
        className: edgeKind === 'exec' ? 'exec-edge' : undefined,
        animated: false,
        data: { backendEdgeId, edgeKind },
      });
      return;
    }
    bindings.forEach((fieldBinding, bindingIndex) => {
      const sourcePath = fieldBinding.source?.path ?? legacyFieldPath(fieldBinding.source?.field_path ?? '');
      const sourceField = sourcePath.map(String).join(' / ');
      const targetPath = fieldBinding.target_path ?? legacyFieldPath(fieldBinding.target_field ?? '');
      const targetField = targetPath.map(String).join(' / ');
      edges.push({
        id: `edge-view-${index}-${bindingIndex}`,
        source,
        target,
        sourceHandle: sourcePin ? handles.register(sourcePin, sourcePath) : undefined,
        targetHandle: targetPin ? handles.register(targetPin, targetPath) : undefined,
        label: sourceField && targetField
          ? `${sourceField} -> ${targetField}`
          : sourcePin && targetPin ? `${sourcePin} -> ${targetPin}` : undefined,
        animated: false,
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
  target_path?: (string | number)[];
  source?: {
    field_path?: string;
    path?: (string | number)[];
  };
}

function pluginNodeData(
  node: OpenOceanGraphNode,
  pluginMetadata?: Record<string, PluginInspectResponse>,
  template?: BlueprintNodeTemplate,
  exposeExecSockets = false,
): PluginNodeData {
  const metadata = node.plugin_id && node.plugin_version
    ? pluginMetadata?.[pluginKey(node.plugin_id, node.plugin_version)]
    : undefined;
  const manifestNode = metadata?.manifest_json.nodes?.find((item) => item.id === node.manifest_node_id);
  const typeLabel = template?.display_name ?? manifestNode?.display_name ?? node.display_name
    ?? node.kind ?? node.executor_kind ?? node.id;
  const instanceAlias = typeof node.metadata?.ui?.instance_alias === 'string'
    ? node.metadata.ui.instance_alias.trim()
    : '';
  return {
    cardParameters: cardParametersForNode(node.metadata?.ui?.card_profile, node.manifest_node_id),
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
    targetAssetId: (node.language as { target_asset_id?: string } | undefined)?.target_asset_id,
    inputs: portsWithFields(node.inputs ?? [], metadata, template?.sockets),
    outputs: portsWithFields(node.outputs ?? [], metadata, template?.sockets),
    parameters: [...new Set(template?.sockets.filter(s => s.socket_kind === "parameter").map(s => s.pin_id))]
      .map(id => ({ id, label: "模型选项", schemaId: "", fields: (template?.sockets ?? [])
        .filter(s => s.socket_kind === "parameter" && s.pin_id === id).map(s => socketField(s, metadata)) })),
    execInputs: exposeExecSockets ? template?.sockets.filter((socket) =>
      socket.direction === 'input' && socket.socket_kind === 'exec') : [],
    execOutputs: exposeExecSockets ? template?.sockets.filter((socket) =>
      socket.direction === 'output' && socket.socket_kind === 'exec') : [],
  };
}

function indexTemplates(nodeTemplates?: BlueprintNodeTemplate[]) {
  const byPlugin = new Map<string, Map<string, Map<string, BlueprintNodeTemplate>>>();
  for (const template of nodeTemplates ?? []) {
    let byVersion = byPlugin.get(template.plugin_id);
    if (!byVersion) {
      byVersion = new Map();
      byPlugin.set(template.plugin_id, byVersion);
    }
    let byManifestNode = byVersion.get(template.plugin_version);
    if (!byManifestNode) {
      byManifestNode = new Map();
      byVersion.set(template.plugin_version, byManifestNode);
    }
    if (!byManifestNode.has(template.manifest_node_id)) {
      byManifestNode.set(template.manifest_node_id, template);
    }
  }
  return {
    get(node: OpenOceanGraphNode) {
      return byPlugin.get(String(node.plugin_id ?? ''))
        ?.get(String(node.plugin_version ?? ''))
        ?.get(String(node.manifest_node_id ?? ''));
    },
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
  sockets?: BlueprintSocketDescriptor[],
): PortView[] {
  return ports.filter(port => port.kind !== "exec").map((port) => ({
    id: port.id,
    label: port.display_name ?? port.id,
    schemaId: port.schema_id ?? port.type_id ?? 'unknown schema',
    typeId: port.type_id ?? '',
    wholeObject: sockets?.some(s => s.pin_id === port.id && s.field_path === "" && s.socket_kind === "data"),
    fields: sockets?.some(s => s.pin_id === port.id && s.field_path === "" && s.socket_kind === "data")
      ? sockets.filter(s => s.pin_id === port.id && s.field_path !== "").map(s => socketField(s, metadata))
      : fieldsForSchema(metadata, port.schema_id),
    groups: groupsForSchema(metadata, port.schema_id),
  }));
}

function socketField(s: BlueprintSocketDescriptor, metadata?: PluginInspectResponse) {
  return { form: parameterForms(metadata, s.schema_id)?.[s.field_path],
    path: s.path, defaultData: s.has_default ? s.default_data : undefined,
    id: s.field_path, label: s.display_name || s.field_path, type: s.value_type,
    required: s.required, defaultValue: s.default_value, unit: s.unit, group: s.group, min: s.min, max: s.max,
    visibility: s.importance, importance: s.importance, widget: s.widget,
    connectable: s.connectable, enumValues: s.enum_values, description: s.description };
}

export { pluginKey };
