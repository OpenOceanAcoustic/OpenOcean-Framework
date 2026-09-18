import { ValidatedFieldInput } from './PluginNode';
import { readPath, legacyFieldPath } from '../blueprint/fieldPath';
import { useEffect, useState } from 'react';
import { Handle, Position, type NodeProps } from '@xyflow/react';
import type { BlueprintSocketDescriptor } from '../api/client';
import type { NodeRuntimeState } from '../studio/runtimeStatus';
import { runtimeStateLabel } from '../i18n/zh-CN';
import { NodeDeleteButton, type NodeDeleteAction } from './NodeDeleteButton';
import type { PortFieldView } from './PluginNode';

export interface FlowNodeData extends NodeDeleteAction {
  label: string;
  nodeId: string;
  flowNodeKind: string;
  sockets: BlueprintSocketDescriptor[];
  payload?: Record<string, unknown>;
  connectedHandles?: string[];
  disabled?: boolean;
  runtimeStatus?: NodeRuntimeState;
  onFieldValueChange?: (
    nodeId: string,
    pinId: string,
    field: PortFieldView,
    value: unknown,
  ) => void;
}

export function FlowNode({ data, selected }: NodeProps) {
  const node = data as unknown as FlowNodeData;
  const inputs = node.sockets.filter((socket) => socket.direction === 'input');
  const outputs = node.sockets.filter((socket) => socket.direction === 'output');
  return <div className={selected ? 'flow-node selected' : 'flow-node'}>
    <header>
      <strong>{node.label}</strong>
      <span className={`node-runtime-chip state-${node.runtimeStatus ?? 'idle'}`}>
        {runtimeStateLabel(node.runtimeStatus ?? 'idle')}
      </span>
      <NodeDeleteButton nodeId={node.nodeId} label={node.label} action={node} />
    </header>
    <div className="flow-node-kind">{node.flowNodeKind}</div>
    <div className="flow-socket-columns">
      <FlowSocketColumn direction="input" sockets={inputs} node={node} />
      <FlowSocketColumn direction="output" sockets={outputs} node={node} />
    </div>
  </div>;
}

function FlowSocketColumn({ direction, sockets, node }: {
  direction: 'input' | 'output'; sockets: BlueprintSocketDescriptor[]; node: FlowNodeData;
}) {
  return <div className={`flow-socket-column ${direction}`}>
    {sockets.map((socket) => {
      const isExec = (socket.socket_kind ?? 'data') === 'exec';
      const handleId = socket.handle_id || ((socket.socket_kind ?? 'data') === 'exec'
        ? socket.pin_id : `${socket.pin_id}::${socket.field_path}`);
      const connected = node.connectedHandles?.includes(handleId) ?? false;
      return <div className={`flow-socket-row ${isExec ? 'exec' : 'data'}`} key={socket.socket_id}>
        <Handle
          className={isExec ? 'exec-handle' : 'field-handle'}
          type={direction === 'input' ? 'target' : 'source'}
          position={direction === 'input' ? Position.Left : Position.Right}
          id={handleId}
          data-handleid={handleId}
        />
        <span>{socket.display_name || socket.field_path || socket.pin_id}</span>
        {!isExec && direction === 'input' && !connected
          ? <FlowFieldEditor node={node} socket={socket} />
          : null}
        {!isExec && direction === 'input' && connected
          ? <span className="field-upstream">由上游提供</span>
          : null}
      </div>;
    })}
  </div>;
}

function FlowFieldEditor({ node, socket }: {
  node: FlowNodeData;
  socket: BlueprintSocketDescriptor;
}) {
  const field = socketField(socket);
  const current = readPath(node.payload ?? {}, field.path ?? legacyFieldPath(field.id)) ?? field.defaultData;
  const commit = (value: unknown) =>
    node.onFieldValueChange?.(node.nodeId, socket.pin_id, field, value);
  const label = socket.display_name || socket.field_path || socket.pin_id;
  if (field.enumValues?.length) {
    return <select className="node-field-editor nodrag" aria-label={label}
      value={String(current ?? '')} disabled={node.disabled}
      onChange={(event) => commit(event.target.value)}>
      <option value="" disabled={field.required}>{field.required ? '请选择…' : '未设置'}</option>
      {field.enumValues.map((value) => <option value={value} key={value}>{value}</option>)}
    </select>;
  }
  if (field.widget === 'checkbox' || field.type === 'bool') {
    return <input className="node-field-editor nodrag" type="checkbox" aria-label={label}
      checked={Boolean(current)} disabled={node.disabled}
      onChange={(event) => commit(event.target.checked)} />;
  }
  return <ValidatedFieldInput field={field} current={current} disabled={node.disabled}
    commit={commit} ariaLabel={label} />;
}

function socketField(socket: BlueprintSocketDescriptor): PortFieldView {
  return {
    id: socket.field_path,
    path: socket.path ?? legacyFieldPath(socket.field_path),
    defaultData: socket.has_default ? socket.default_data : undefined,
    label: socket.display_name || socket.field_path,
    type: socket.value_type || socket.type_id,
    required: socket.required,
    defaultValue: socket.default_value || undefined,
    unit: socket.unit || undefined,
    group: socket.group || 'Flow',
    visibility: 'normal',
    importance: socket.importance || 'normal',
    widget: socket.widget,
    connectable: socket.connectable,
    enumValues: socket.enum_values,
    description: socket.description || undefined,
  };
}
