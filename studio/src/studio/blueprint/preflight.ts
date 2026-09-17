import { readPath, legacyFieldPath } from '../../blueprint/fieldPath';
import type { Edge, Node } from '@xyflow/react';

import type { PluginNodeData, PortFieldView, PortView } from '../../components/PluginNode';
import type { FlowNodeData } from '../../components/FlowNode';

export interface BlueprintPreflightProblem {
  code: 'empty_graph' | 'required_input_missing' | 'invalid_enum_value'
    | 'duplicate_target_connection' | 'unknown_source_node' | 'unknown_target_node'
    | 'unknown_source_socket' | 'unknown_target_socket';
  message: string;
  nodeId?: string;
  pinId?: string;
  fieldPath?: string;
  edgeId?: string;
}

export function preflightBlueprint(nodes: Node[], edges: Edge[]): BlueprintPreflightProblem[] {
  if (nodes.length === 0) {
    return [{ code: 'empty_graph', message: '蓝图中没有可运行节点。' }];
  }

  const problems: BlueprintPreflightProblem[] = [];
  const nodesById = new Map(nodes.map((node) => [node.id, node]));
  const targetCounts = new Map<string, Map<string, number>>();

  for (const edge of edges) {
    const source = nodesById.get(edge.source);
    const target = nodesById.get(edge.target);
    if (!source) {
      problems.push({ code: 'unknown_source_node', edgeId: edge.id, nodeId: edge.source, message: `连线 ${edge.id} 的上游节点不存在。` });
    }
    if (!target) {
      problems.push({ code: 'unknown_target_node', edgeId: edge.id, nodeId: edge.target, message: `连线 ${edge.id} 的下游节点不存在。` });
    }
    if (source && edge.sourceHandle && !socketIds(source, 'output').has(String(edge.sourceHandle))) {
      problems.push({ code: 'unknown_source_socket', edgeId: edge.id, nodeId: edge.source, message: `连线 ${edge.id} 的输出端点不存在。` });
    }
    if (target && edge.targetHandle && !socketIds(target, 'input').has(String(edge.targetHandle))) {
      problems.push({ code: 'unknown_target_socket', edgeId: edge.id, nodeId: edge.target, message: `连线 ${edge.id} 的输入端点不存在。` });
    }
    if (edge.targetHandle) {
      let sockets = targetCounts.get(edge.target);
      if (!sockets) { sockets = new Map(); targetCounts.set(edge.target, sockets); }
      const handle = String(edge.targetHandle);
      sockets.set(handle, (sockets.get(handle) ?? 0) + 1);
    }
  }

  for (const [target, sockets] of targetCounts) for (const [handle, count] of sockets) {
    if (count > 1) problems.push({ code: 'duplicate_target_connection', nodeId: target,
      message: `输入端点 ${handle} 被重复连接。` });
  }

  for (const node of nodes) {
    if (node.type === 'flowNode') {
      const data = node.data as unknown as Partial<FlowNodeData>;
      const payload = isRecord(data.payload) ? data.payload : {};
      for (const socket of data.sockets ?? []) {
        if (socket.direction !== 'input' || (socket.socket_kind ?? 'data') === 'exec') continue;
        const handleId = socket.handle_id || socketHandleId(socket);
        const connected = targetCounts.get(node.id)?.has(handleId) ?? false;
        const value = readPath(payload, socket.path ?? legacyFieldPath(socket.field_path));
        if (socket.required && !connected && !hasValue(value) && !socket.has_default && !socket.default_value) {
          problems.push({
            code: 'required_input_missing', nodeId: node.id, pinId: socket.pin_id,
            fieldPath: socket.field_path,
            message: `${data.label ?? node.id} 的必填输入 ${socket.display_name || socket.field_path} 未连接且没有固定值或默认值。`,
          });
        }
        if (!connected && hasValue(value) && socket.enum_values.length > 0 &&
            !socket.enum_values.includes(String(value))) {
          problems.push({
            code: 'invalid_enum_value', nodeId: node.id, pinId: socket.pin_id,
            fieldPath: socket.field_path,
            message: `${data.label ?? node.id} 的 ${socket.display_name || socket.field_path} 不属于声明的枚举值。`,
          });
        }
      }
      continue;
    }
    const data = node.data as unknown as Partial<PluginNodeData>;
    if (!Array.isArray(data.inputs)) continue;
    const payload = isRecord(data.payload) ? data.payload : {};
    for (const port of data.inputs) {
      for (const field of port.fields) {
        const connected = targetCounts.get(node.id)?.has(field.handleId || `${port.id}::${field.id}`) ?? false;
        const value = readPath(payload, field.path ?? legacyFieldPath(field.id));
        if (field.required && !connected && !hasValue(value) && !hasSchemaDefault(field)) {
          problems.push({
            code: 'required_input_missing',
            nodeId: node.id,
            pinId: port.id,
            fieldPath: field.id,
            message: `${data.label ?? node.id} 的必填输入 ${field.label || field.id} 未连接且没有固定值或默认值。`,
          });
        }
        if (!connected && hasValue(value) && field.enumValues?.length &&
            !field.enumValues.includes(String(value))) {
          problems.push({
            code: 'invalid_enum_value',
            nodeId: node.id,
            pinId: port.id,
            fieldPath: field.id,
            message: `${data.label ?? node.id} 的 ${field.label || field.id} 不属于插件声明的枚举值。`,
          });
        }
      }
    }
  }
  return problems;
}

function socketIds(node: Node, direction: 'input' | 'output'): Set<string> {
  const data = node.data as unknown as Partial<PluginNodeData & FlowNodeData>;
  if (Array.isArray(data.sockets)) {
    return new Set(data.sockets
      .filter((socket) => socket.direction === direction)
      .map(socketHandleId));
  }
  const ports = (direction === 'input' ? data.inputs : data.outputs) as PortView[] | undefined;
  const ids = new Set<string>();
  const builtins = node.data as { outputHandle?: string; inputHandle?: string; summaryHandle?: string };
  if (direction === 'output' && builtins.outputHandle) ids.add(builtins.outputHandle);
  if (direction === 'input') {
    if (builtins.inputHandle) ids.add(builtins.inputHandle);
    if (builtins.summaryHandle) ids.add(builtins.summaryHandle);
  }
  for (const port of ports ?? []) {
    if (port.handleId) ids.add(port.handleId);
    for (const field of port.fields) ids.add(field.handleId || `${port.id}::${field.id}`);
  }
  return ids;
}

function hasValue(value: unknown): boolean {
  return value !== undefined && value !== null && value !== '';
}

function hasSchemaDefault(field: PortFieldView): boolean {
  return field.defaultData !== undefined
    || (field.defaultValue !== undefined && field.defaultValue !== '');
}

function socketHandleId(socket: FlowNodeData['sockets'][number]): string {
  if (socket.handle_id) return socket.handle_id;
  return (socket.socket_kind ?? 'data') === 'exec'
    ? socket.pin_id : `${socket.pin_id}::${socket.field_path}`;
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}
