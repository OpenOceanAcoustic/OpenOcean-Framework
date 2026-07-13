import { Handle, Position, type NodeProps } from '@xyflow/react';
import { LineChart, Plus, Save } from 'lucide-react';
import type { NodeRuntimeState } from '../studio/runtimeStatus';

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

export interface PluginNodeData {
  label: string;
  nodeId: string;
  manifestNodeId?: string;
  pluginId?: string;
  pluginVersion?: string;
  inputs: PortView[];
  outputs: PortView[];
  disabled?: boolean;
  runtimeStatus?: NodeRuntimeState;
  connectedHandles?: string[];
  onCreateControl?: (nodeId: string, port: PortView, field: PortFieldView) => void;
  onCreateSink?: (nodeId: string, port: PortView, field: PortFieldView, sinkKind: 'save' | 'plot') => void;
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
          <span className={`node-runtime-chip state-${node.runtimeStatus ?? 'idle'}`}>{node.runtimeStatus ?? 'idle'}</span>
        </div>
        <span>{node.pluginId ? `${node.pluginId}@${node.pluginVersion ?? 'unknown'}` : node.nodeId}</span>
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
      <div className="port-column-title">{direction === 'input' ? 'Inputs' : 'Outputs'}</div>
      {ports.length === 0 ? (
        <div className="port-empty">none</div>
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
          <summary>{group}</summary>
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
                <span title={field.description || field.id}>{field.label}</span>
                <code>{field.type}{field.unit ? ` ${field.unit}` : ''}</code>
                {direction === 'input' && field.connectable ? (
                  <button
                    className="field-action nodrag"
                    type="button"
                    title="Create a value control and connect it to this field"
                    disabled={node.disabled}
                    onClick={(event) => {
                      event.stopPropagation();
                      node.onCreateControl?.(node.nodeId, port, field);
                    }}
                  >
                    <Plus size={12} aria-hidden="true" />
                  </button>
                ) : null}
                {direction === 'output' && field.connectable ? (
                  <div className="field-actions">
                    <button
                      className="field-action nodrag"
                      type="button"
                      title="Connect this output field to a Save sink"
                      disabled={node.disabled}
                      onClick={(event) => {
                        event.stopPropagation();
                        node.onCreateSink?.(node.nodeId, port, field, 'save');
                      }}
                    >
                      <Save size={12} aria-hidden="true" />
                    </button>
                    <button
                      className="field-action nodrag"
                      type="button"
                      title="Connect this output field to a Plot Preview sink"
                      disabled={node.disabled}
                      onClick={(event) => {
                        event.stopPropagation();
                        node.onCreateSink?.(node.nodeId, port, field, 'plot');
                      }}
                    >
                      <LineChart size={12} aria-hidden="true" />
                    </button>
                  </div>
                ) : null}
              </div>
            ))}
          </div>
        </details>
      ))}
    </div>
  );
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
