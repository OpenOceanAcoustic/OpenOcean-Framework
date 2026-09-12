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
  const targetCounts = new Map<string, number>();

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
      const key = `${edge.target}::${String(edge.targetHandle)}`;
      targetCounts.set(key, (targetCounts.get(key) ?? 0) + 1);
    }
  }

  for (const [target, count] of targetCounts) {
    if (count > 1) {
      problems.push({ code: 'duplicate_target_connection', message: `输入端点 ${target} 被重复连接。` });
    }
  }

  for (const node of nodes) {
    if (node.type === 'flowNode') {
      const data = node.data as unknown as Partial<FlowNodeData>;
      const payload = isRecord(data.payload) ? data.payload : {};
      for (const socket of data.sockets ?? []) {
        if (socket.direction !== 'input' || (socket.socket_kind ?? 'data') === 'exec') continue;
        const handleId = socket.field_path ? `${socket.pin_id}::${socket.field_path}` : socket.pin_id;
        const connected = targetCounts.has(`${node.id}::${handleId}`);
        const value = valueAtPath(payload, socket.field_path);
        if (socket.required && !connected && !hasValue(value) && !socket.default_value) {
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
        const connected = targetCounts.has(`${node.id}::${port.id}::${field.id}`);
        const value = valueAtPath(payload, field.id);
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
      .map((socket) => (socket.socket_kind ?? 'data') === 'exec' || !socket.field_path
        ? socket.pin_id
        : `${socket.pin_id}::${socket.field_path}`));
  }
  const ports = (direction === 'input' ? data.inputs : data.outputs) as PortView[] | undefined;
  const ids = new Set<string>();
  for (const port of ports ?? []) {
    ids.add(port.id);
    for (const field of port.fields) ids.add(`${port.id}::${field.id}`);
  }
  return ids;
}

function valueAtPath(root: Record<string, unknown>, path: string): unknown {
  let value: unknown = root;
  for (const part of path.split('.').filter(Boolean)) {
    if (!isRecord(value) || !(part in value)) return undefined;
    value = value[part];
  }
  return value;
}

function hasValue(value: unknown): boolean {
  return value !== undefined && value !== null && value !== '';
}

function hasSchemaDefault(field: PortFieldView): boolean {
  return field.defaultValue !== undefined && field.defaultValue !== '';
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}
