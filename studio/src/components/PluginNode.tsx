import { Handle, Position, type NodeProps } from '@xyflow/react';
import type { NodeRuntimeState } from '../studio/runtimeStatus';
import { fieldLabel, groupLabel, runtimeStateLabel } from '../i18n/zh-CN';
import { NodeDeleteButton, type NodeDeleteAction } from './NodeDeleteButton';
import type { BlueprintSocketDescriptor } from '../api/client';

export interface PortFieldView {
  id: string;
  label: string;
  type: string;
  required: boolean;
  defaultValue?: string;
  unit?: string;
  min?: number | null;
  max?: number | null;
  group: string;
  parentPath?: string;
  visibility: 'primary' | 'normal' | 'advanced' | 'hidden' | string;
  importance?: 'critical' | 'primary' | 'normal' | 'advanced' | 'hidden' | string;
  widget: string;
  connectable: boolean;
  enumValues?: string[];
  description?: string;
}

export interface PortGroupView {
  path: string;
  parentPath?: string;
  label: string;
  importance: 'critical' | 'primary' | 'normal' | 'advanced' | 'hidden' | string;
  expansion: 'auto' | 'expanded' | 'collapsed' | string;
  description?: string;
  displayOrder?: number;
}

export interface PortView {
  id: string;
  label: string;
  schemaId: string;
  typeId?: string;
  fields: PortFieldView[];
  wholeObject?: boolean;
  groups?: PortGroupView[];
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
  packageExecutionKind?: string;
  inputs: PortView[];
  outputs: PortView[];
  parameters?: PortView[];
  execInputs?: BlueprintSocketDescriptor[];
  execOutputs?: BlueprintSocketDescriptor[];
  disabled?: boolean;
  runtimeStatus?: NodeRuntimeState;
  connectedHandles?: string[];
  payload?: Record<string, unknown>;
  onOpenComposite?: (nodeId: string) => void;
  onFieldValueChange?: (nodeId: string, pinId: string, field: PortFieldView, value: unknown) => void;
}

export function PluginNode({ data, selected }: NodeProps) {
  const node = data as unknown as PluginNodeData;
  return (
    <div className={selected ? 'plugin-node selected' : 'plugin-node'}
      onDoubleClick={(event) => {
        if (node.onOpenComposite) { event.stopPropagation(); node.onOpenComposite(node.nodeId); }
      }}>
      <div className="plugin-node-header">
        <div className="node-title-line">
          <strong>{node.label}</strong>
          <div className="node-card-actions">
            <span className={`node-runtime-chip state-${node.runtimeStatus ?? 'idle'}`}>
              {runtimeStateLabel(node.runtimeStatus ?? 'idle')}
            </span>
            <NodeDeleteButton nodeId={node.nodeId} label={node.label} action={node} />
          </div>
        </div>
        <span>{node.instanceAlias ? `${node.typeLabel ?? node.nodeId} / ` : ''}
          {node.pluginDisplayName ?? node.pluginId ?? node.nodeId}
          {node.pluginId ? ` / ${node.pluginId}@${node.pluginVersion ?? 'unknown'}` : ''}
        </span>
      </div>
      <ExecSocketBar inputs={node.execInputs ?? []} outputs={node.execOutputs ?? []}
        connectedHandles={new Set(node.connectedHandles ?? [])} />
      <div className="plugin-node-body">
        <PortColumn direction="input" node={node} ports={node.inputs ?? []} />
        <PortColumn direction="output" node={node} ports={node.outputs ?? []} />
      </div>
      {node.parameters?.length ? <section className="node-parameters">
        <strong>模型选项</strong>
        {node.parameters.map((port) => <FieldGroups key={port.id} direction="input" node={node} port={port} startOpen />)}
      </section> : null}
      {node.manifestNodeId ? <div className="plugin-node-foot">{node.manifestNodeId}</div> : null}
    </div>
  );
}

function ExecSocketBar({ inputs, outputs, connectedHandles }: {
  inputs: BlueprintSocketDescriptor[];
  outputs: BlueprintSocketDescriptor[];
  connectedHandles: Set<string>;
}) {
  if (inputs.length === 0 && outputs.length === 0) return null;
  return <div className="plugin-exec-control-bar" aria-label="执行端口">
    <ExecSocketGroup direction="input" sockets={inputs} connectedHandles={connectedHandles} />
    <ExecSocketGroup direction="output" sockets={outputs} connectedHandles={connectedHandles} />
  </div>;
}

function ExecSocketGroup({ direction, sockets, connectedHandles }: {
  direction: 'input' | 'output'; sockets: BlueprintSocketDescriptor[];
  connectedHandles: Set<string>;
}) {
  return <div className={`plugin-exec-group ${direction}`}>
    {sockets.map((socket) => {
      const connected = connectedHandles.has(socket.pin_id);
      const failure = direction === 'output' && socket.outcome_class === 'failure';
      return <div className={`plugin-exec-socket${failure ? ' failure-outcome' : ''}${connected ? ' connected' : ''}`}
        key={socket.socket_id}>
      <Handle className="exec-handle"
        type={direction === 'input' ? 'target' : 'source'}
        position={direction === 'input' ? Position.Left : Position.Right}
        id={socket.pin_id} />
      <span>{socket.display_name || socket.pin_id}</span>
      {failure ? <small className="failure-route-badge">
        {connected ? '失败 → 已连接' : '默认失败路由 → 图失败'}
      </small> : null}
    </div>})}
  </div>;
}

function PortColumn({ direction, node, ports }: {
  direction: 'input' | 'output'; node: PluginNodeData; ports: PortView[];
}) {
  return (
    <div className={`port-column ${direction}`}>
      <div className="port-column-title">{direction === 'input' ? '输入' : '输出'}</div>
      {ports.length === 0 ? <div className="port-empty">无</div> : ports.map((port, index) => (
        <div className="port-row" key={port.id}>
          <div className="port-label">
            {port.wholeObject ? <Handle type={direction === "input" ? "target" : "source"}
              position={direction === "input" ? Position.Left : Position.Right} id={port.id} /> : null}
            <strong>{port.label}</strong><span>{port.schemaId}</span>
          </div>
          <FieldGroups direction={direction} node={node} port={port} startOpen={index === 0} />
        </div>
      ))}
    </div>
  );
}

function FieldGroups({ direction, node, port, startOpen }: {
  direction: 'input' | 'output'; node: PluginNodeData; port: PortView; startOpen: boolean;
}) {
  const visibleFields = port.fields.filter((field) => field.visibility !== 'hidden');
  if (visibleFields.length === 0) {
    return <div className="field-list"><span className="field-chip">schema</span></div>;
  }
  if (port.groups?.length) {
    const rootFields = visibleFields.filter((field) => !field.parentPath);
    return (
      <div className="field-groups field-tree">
        {rootFields.length ? <RootFieldRows direction={direction} node={node} port={port} fields={rootFields} /> : null}
        <NestedGroups direction={direction} node={node} port={port} parentPath="" startOpen={startOpen} />
      </div>
    );
  }
  return (
    <div className="field-groups">
      {groupFields(visibleFields).map(([group, fields]) => (
        <details className="field-group" key={group}
          open={startOpen || fields.some((field) => field.visibility === 'primary')}>
          <summary>{groupLabel(group)}</summary>
          <FieldRows direction={direction} node={node} port={port} fields={fields} />
        </details>
      ))}
    </div>
  );
}

function RootFieldRows({ direction, node, port, fields }: {
  direction: 'input' | 'output'; node: PluginNodeData; port: PortView; fields: PortFieldView[];
}) {
  const advanced = fields.filter((field) => field.importance === 'advanced' || field.visibility === 'advanced');
  const common = fields.filter((field) => !advanced.includes(field));
  return <>
    <FieldRows direction={direction} node={node} port={port} fields={common} />
    {advanced.length ? (
      <details className="field-group field-tree-group importance-advanced">
        <summary>高级参数</summary>
        <FieldRows direction={direction} node={node} port={port} fields={advanced} />
      </details>
    ) : null}
  </>;
}

function NestedGroups({ direction, node, port, parentPath, startOpen }: {
  direction: 'input' | 'output'; node: PluginNodeData; port: PortView;
  parentPath: string; startOpen: boolean;
}) {
  const groups = [...(port.groups ?? [])]
    .filter((group) => (group.parentPath ?? '') === parentPath && group.importance !== 'hidden')
    .sort((left, right) => (left.displayOrder ?? 9999) - (right.displayOrder ?? 9999));
  return <>{groups.map((group) => {
    const fields = port.fields.filter((field) =>
      field.parentPath === group.path && field.visibility !== 'hidden');
    const open = group.expansion === 'expanded' ||
      (group.expansion === 'auto' &&
        (startOpen || group.importance === 'critical' || group.importance === 'primary'));
    return (
      <details className={`field-group field-tree-group importance-${group.importance}`}
        key={group.path} open={open}>
        <summary title={group.description}>{group.label}</summary>
        <div className="field-tree-children">
          <FieldRows direction={direction} node={node} port={port} fields={fields} />
          <NestedGroups direction={direction} node={node} port={port}
            parentPath={group.path} startOpen={false} />
        </div>
      </details>
    );
  })}</>;
}

function FieldRows({ direction, node, port, fields }: {
  direction: 'input' | 'output'; node: PluginNodeData; port: PortView; fields: PortFieldView[];
}) {
  return <div className="field-rows">{fields.map((field) => {
    const connected = node.connectedHandles?.includes(`${port.id}::${field.id}`) ?? false;
    return <div className={fieldRowClass(field, connected)} key={`${port.id}:${field.id}`}>
      {field.connectable ? <Handle className="field-handle"
        type={direction === 'input' ? 'target' : 'source'}
        position={direction === 'input' ? Position.Left : Position.Right}
        id={`${port.id}::${field.id}`} /> : null}
      <span title={field.description || field.id}>
        {fieldLabel(field.id) === field.id ? field.label : fieldLabel(field.id)}
      </span>
      <code>{field.type}{field.unit ? ` ${field.unit}` : ''}</code>
      {direction === 'input' && !connected && !port.wholeObject ? <FieldEditor node={node} port={port} field={field} /> : null}
      {direction === 'input' && connected ? <span className="field-upstream">由上游提供</span> : null}
    </div>;
  })}</div>;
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
  return <input className="node-field-editor nodrag"
    type={field.widget === 'number' || ['float64', 'int64'].includes(field.type) ? 'number' : 'text'}
    min={field.min ?? undefined} max={field.max ?? undefined}
    defaultValue={typeof current === 'object' ? JSON.stringify(current) : String(current ?? '')}
    disabled={node.disabled} onBlur={(event) => {
      const raw = event.target.value;
      if (field.widget === 'number' || ['float64', 'int64'].includes(field.type)) {
        if (raw.trim() === '') { commit(null); return; }
        const numeric = Number(raw);
        if (Number.isFinite(numeric) && (field.min == null || numeric >= field.min) &&
            (field.max == null || numeric <= field.max)) commit(numeric);
      }
      else if (field.widget === 'json' || field.widget === 'array' || field.type === 'json') {
        try { commit(JSON.parse(raw)); } catch { /* Keep the previous valid value. */ }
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
