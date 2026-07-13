import type { Node } from '@xyflow/react';

import {
  controlValueField,
  formatInputValue,
  groupSocketFields,
  sinkPathField,
} from '../../blueprint/schemaInterpreter';
import type { PluginNodeData, PortFieldView } from '../../components/PluginNode';
import type { SinkNodeData } from '../../components/SinkNode';
import type { ValueControlNodeData } from '../../components/ValueControlNode';

export function SocketInspector({
  node,
  payload,
  connectedHandles,
  onChange,
  onApply,
  disabled,
}: {
  node?: Node;
  payload: Record<string, unknown>;
  connectedHandles: Set<string>;
  onChange: (field: PortFieldView, rawValue: unknown) => void;
  onApply: () => void;
  disabled: boolean;
}) {
  if (!node) return <span className="small-muted">Select a node to inspect its sockets.</span>;
  if (node.type === 'valueControlNode') {
    const data = node.data as unknown as ValueControlNodeData;
    const valueField = controlValueField(data, payload);
    return (
      <div className="field-editor">
        <SelectedNodeTitle label={data.label} detail={data.manifestNodeId} />
        <label className="field-editor-row">
          <span>Value</span>
          <FieldInput field={valueField} value={payload.value} disabled={disabled} onChange={(value) => onChange(valueField, value)} />
        </label>
        <button type="button" onClick={onApply} disabled={disabled}>Apply Control</button>
      </div>
    );
  }
  if (node.type === 'sinkNode') {
    const data = node.data as unknown as SinkNodeData;
    const pathField = sinkPathField();
    return (
      <div className="field-editor">
        <SelectedNodeTitle label={data.label} detail={data.manifestNodeId} />
        <label className="field-editor-row">
          <span>{data.sinkKind === 'plot-preview' ? 'Preview path' : 'Save path'}</span>
          <FieldInput field={pathField} value={payload.path} disabled={disabled} onChange={(value) => onChange(pathField, value)} />
        </label>
        <button type="button" onClick={onApply} disabled={disabled}>Apply Sink</button>
      </div>
    );
  }

  const plugin = node.data as unknown as PluginNodeData;
  const fields = [
    ...plugin.inputs.flatMap((port) => port.fields.filter((field) => field.visibility !== 'hidden').map((field) => ({ direction: 'input' as const, port, field }))),
    ...plugin.outputs.flatMap((port) => port.fields.filter((field) => field.visibility !== 'hidden').map((field) => ({ direction: 'output' as const, port, field }))),
  ];
  if (fields.length === 0) return <span className="small-muted">No declared field sockets.</span>;
  return (
    <div className="socket-inspector">
      <SelectedNodeTitle label={plugin.label} detail={plugin.manifestNodeId ?? plugin.nodeId} />
      {groupSocketFields(fields).map(([group, groupFields]) => (
        <details className="field-editor-group" key={group} open={groupFields.some((item) => item.field.visibility === 'primary')}>
          <summary>{group}</summary>
          <div className="socket-field-list">
            {groupFields.map(({ direction, port, field }) => {
              const connected = connectedHandles.has(`${port.id}::${field.id}`);
              return (
                <div className="socket-field-row" key={`${direction}:${port.id}:${field.id}`}>
                  <div><strong>{field.label}</strong><span>{direction} / {port.id}</span></div>
                  <code>{field.type}{field.unit ? ` ${field.unit}` : ''}</code>
                  <span className={connected ? 'socket-status connected' : 'socket-status'}>{connected ? 'connected' : 'open'}</span>
                </div>
              );
            })}
          </div>
        </details>
      ))}
    </div>
  );
}

function SelectedNodeTitle({ label, detail }: { label: string; detail: string }) {
  return <div className="selected-node-title"><strong>{label}</strong><span>{detail}</span></div>;
}

function FieldInput({
  field,
  value,
  disabled,
  onChange,
}: {
  field: PortFieldView;
  value: unknown;
  disabled: boolean;
  onChange: (value: unknown) => void;
}) {
  if (field.enumValues && field.enumValues.length > 0) {
    return (
      <select value={String(value ?? '')} disabled={disabled} onChange={(event) => onChange(event.target.value)}>
        {field.enumValues.map((item) => <option value={item} key={item}>{item}</option>)}
      </select>
    );
  }
  if (field.widget === 'checkbox' || field.type === 'bool') {
    return <input type="checkbox" checked={Boolean(value)} disabled={disabled} onChange={(event) => onChange(event.target.checked)} />;
  }
  if (field.widget === 'json' || field.widget === 'array' || field.widget === 'object') {
    return <textarea value={formatInputValue(value)} disabled={disabled} rows={3} onChange={(event) => onChange(event.target.value)} />;
  }
  const numeric = field.widget === 'number' || field.type === 'float64' || field.type === 'int64';
  return <input type={numeric ? 'number' : 'text'} value={formatInputValue(value)} disabled={disabled} onChange={(event) => onChange(event.target.value)} />;
}
