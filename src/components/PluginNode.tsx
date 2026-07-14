import { Handle, Position, type NodeProps } from '@xyflow/react';
import type { NodeRuntimeState } from '../studio/runtimeStatus';
import { fieldLabel, groupLabel, runtimeStateLabel } from '../i18n/zh-CN';
import { NodeDeleteButton, type NodeDeleteAction } from './NodeDeleteButton';

export interface PortFieldView {
  id: string;
  label: string;
  type: string;
  required: boolean;
  defaultValue?: string;
  unit?: string;
  group: string;
  visibility: 'primary' | 'normal' | 'advanced' | 'hidden' | string;
  importance?: 'critical' | 'primary' | 'normal' | 'advanced' | 'hidden' | string;
  widget: string;
  connectable: boolean;
  enumValues?: string[];
  description?: string;
}

export interface PortView {
  id: string;
  label: string;
  schemaId: string;
  fields: PortFieldView[];
}

export interface PluginNodeData extends NodeDeleteAction {
  label: string;
  typeLabel?: string;
  instanceAlias?: string;
  pluginDisplayName?: string;
  nodeId: string;
  manifestNodeId?: string;
  pluginId?: string;
  pluginVersion?: string;
  inputs: PortView[];
  outputs: PortView[];
  disabled?: boolean;
  runtimeStatus?: NodeRuntimeState;
  connectedHandles?: string[];
  payload?: Record<string, unknown>;
  onFieldValueChange?: (nodeId: string, pinId: string, field: PortFieldView, value: unknown) => void;
}

export function PluginNode({ data, selected }: NodeProps) {
  const node = data as unknown as PluginNodeData;
  const inputs = node.inputs ?? [];
  const outputs = node.outputs ?? [];

  return (
    <div className={selected ? 'plugin-node selected' : 'plugin-node'}>
      <div className="plugin-node-header">
        <div className="node-title-line">
          <strong>{node.label}</strong>
          <div className="node-card-actions">
            <span className={`node-runtime-chip state-${node.runtimeStatus ?? 'idle'}`}>{runtimeStateLabel(node.runtimeStatus ?? 'idle')}</span>
            <NodeDeleteButton nodeId={node.nodeId} label={node.label} action={node} />
          </div>
        </div>
        <span>{node.instanceAlias ? `${node.typeLabel ?? node.nodeId} · ` : ''}{node.pluginDisplayName ?? node.pluginId ?? node.nodeId}{node.pluginId ? ` · ${node.pluginId}@${node.pluginVersion ?? 'unknown'}` : ''}</span>
      </div>
      <div className="plugin-node-body">
        <PortColumn direction="input" node={node} ports={inputs} />
        <PortColumn direction="output" node={node} ports={outputs} />
      </div>
      {node.manifestNodeId ? <div className="plugin-node-foot">{node.manifestNodeId}</div> : null}
    </div>
  );
}

function PortColumn({
  direction,
  node,
  ports,
}: {
  direction: 'input' | 'output';
  node: PluginNodeData;
  ports: PortView[];
}) {
  return (
    <div className={`port-column ${direction}`}>
      <div className="port-column-title">{direction === 'input' ? '输入' : '输出'}</div>
      {ports.length === 0 ? (
        <div className="port-empty">无</div>
      ) : (
        ports.map((port, index) => (
          <div className="port-row" key={port.id}>
            <div className="port-label">
              <strong>{port.label}</strong>
              <span>{port.schemaId}</span>
            </div>
            <FieldGroups direction={direction} node={node} port={port} startOpen={index === 0} />
          </div>
        ))
      )}
    </div>
  );
}

function FieldGroups({
  direction,
  node,
  port,
  startOpen,
}: {
  direction: 'input' | 'output';
  node: PluginNodeData;
  port: PortView;
  startOpen: boolean;
}) {
  const visibleFields = port.fields.filter((field) => field.visibility !== 'hidden');
  if (visibleFields.length === 0) {
    return (
      <div className="field-list">
        <span className="field-chip">schema</span>
      </div>
    );
  }
  const groups = groupFields(visibleFields);
  return (
    <div className="field-groups">
      {groups.map(([group, fields]) => (
        <details className="field-group" key={group} open={startOpen || fields.some((field) => field.visibility === 'primary')}>
          <summary>{groupLabel(group)}</summary>
          <div className="field-rows">
            {fields.map((field) => (
              <div
                className={fieldRowClass(field, node.connectedHandles?.includes(`${port.id}::${field.id}`) ?? false)}
                key={`${port.id}:${field.id}`}
              >
                {field.connectable ? (
                  <Handle
                    className="field-handle"
                    type={direction === 'input' ? 'target' : 'source'}
                    position={direction === 'input' ? Position.Left : Position.Right}
                    id={`${port.id}::${field.id}`}
                  />
                ) : null}
                <span title={field.description || field.id}>{fieldLabel(field.id) === field.id ? field.label : fieldLabel(field.id)}</span>
                <code>{field.type}{field.unit ? ` ${field.unit}` : ''}</code>
                {direction === 'input' && !(node.connectedHandles?.includes(`${port.id}::${field.id}`) ?? false) ? (
                  <FieldEditor node={node} port={port} field={field} />
                ) : null}
                {direction === 'input' && (node.connectedHandles?.includes(`${port.id}::${field.id}`) ?? false) ? (
                  <span className="field-upstream">由上游提供</span>
                ) : null}
              </div>
            ))}
          </div>
        </details>
      ))}
    </div>
  );
}

function FieldEditor({ node, port, field }: { node: PluginNodeData; port: PortView; field: PortFieldView }) {
  const current = pathValue(node.payload ?? {}, field.id) ?? defaultFieldValue(field);
  const commit = (value: unknown) => node.onFieldValueChange?.(node.nodeId, port.id, field, value);
  if (field.enumValues?.length) {
    return <select className="node-field-editor nodrag" aria-label={field.id}
      value={String(current ?? '')} disabled={node.disabled}
      onChange={(event) => commit(event.target.value)}>
      <option value="" disabled={field.required}>{field.required ? '请选择…' : '未设置'}</option>
      {field.enumValues.map((value) => <option value={value} key={value}>{value}</option>)}
    </select>;
  }
  if (field.widget === 'checkbox' || field.type === 'bool') {
    return <input className="node-field-editor nodrag" type="checkbox" checked={Boolean(current)}
      disabled={node.disabled} onChange={(event) => commit(event.target.checked)} />;
  }
  return <input className="node-field-editor nodrag" type={field.widget === 'number' || ['float64', 'int64'].includes(field.type) ? 'number' : 'text'}
    defaultValue={typeof current === 'object' ? JSON.stringify(current) : String(current ?? '')}
    disabled={node.disabled}
    onBlur={(event) => {
      const raw = event.target.value;
      if (field.widget === 'number' || ['float64', 'int64'].includes(field.type)) commit(Number(raw));
      else if (field.widget === 'json' || field.widget === 'array' || field.type === 'json') {
        try { commit(JSON.parse(raw)); } catch { /* Inspector validation keeps the previous value. */ }
      } else commit(raw);
    }} />;
}

function pathValue(root: Record<string, unknown>, path: string): unknown {
  return path.split('.').reduce<unknown>((value, part) =>
    typeof value === 'object' && value !== null ? (value as Record<string, unknown>)[part] : undefined, root);
}

function defaultFieldValue(field: PortFieldView): unknown {
  if (field.defaultValue === undefined || field.defaultValue === '') return '';
  try { return JSON.parse(field.defaultValue); } catch { return field.defaultValue; }
}

function fieldRowClass(field: PortFieldView, connected: boolean): string {
  const classes = ['field-row'];
  if (field.importance === 'critical') classes.push('critical');
  if (field.visibility === 'primary') classes.push('primary');
  if (connected) classes.push('connected');
  return classes.join(' ');
}

function groupFields(fields: PortFieldView[]): Array<[string, PortFieldView[]]> {
  const grouped = new Map<string, PortFieldView[]>();
  fields.forEach((field) => {
    const group = field.group || 'General';
    grouped.set(group, [...(grouped.get(group) ?? []), field]);
  });
  return [...grouped.entries()];
}
