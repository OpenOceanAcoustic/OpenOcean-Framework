import { ParameterInput } from '../../components/ParameterInput';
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
import type { FlowNodeData } from '../../components/FlowNode';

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
  if (!node) return <span className="small-muted">选择节点以查看字段端点。</span>;
  if (node.type === 'valueControlNode') {
    const data = node.data as unknown as ValueControlNodeData;
    const valueField = controlValueField(data, payload);
    return (
      <div className="field-editor">
        <SelectedNodeTitle label={data.label} detail={data.manifestNodeId} />
        <label className="field-editor-row">
          <span>数值</span>
          <FieldInput field={valueField} value={payload.value} disabled={disabled} onChange={(value) => onChange(valueField, value)} />
        </label>
        <button type="button" onClick={onApply} disabled={disabled}>应用控件参数</button>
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
        <button type="button" onClick={onApply} disabled={disabled}>应用输出参数</button>
      </div>
    );
  }
  if (node.type === 'flowNode') {
    const data = node.data as unknown as FlowNodeData;
    return (
      <div className="socket-inspector">
        <SelectedNodeTitle label={data.label} detail="Framework 流程节点" />
        <span className="small-muted">条件和循环参数在节点卡片内编辑；执行端点通过控制流连线驱动。</span>
      </div>
    );
  }

  const plugin = node.data as unknown as PluginNodeData;
  const fields = [
    ...plugin.inputs.flatMap((port) => port.fields.filter((field) => field.visibility !== 'hidden').map((field) => ({ direction: 'input' as const, port, field }))),
    ...plugin.outputs.flatMap((port) => port.fields.filter((field) => field.visibility !== 'hidden').map((field) => ({ direction: 'output' as const, port, field }))),
  ];
  if (fields.length === 0) return <span className="small-muted">该节点未声明字段端点。</span>;
  return (
    <div className="socket-inspector">
      <SelectedNodeTitle label={plugin.label} detail={plugin.manifestNodeId ?? plugin.nodeId} />
      {groupSocketFields(fields).map(([group, groupFields]) => (
        <details className="field-editor-group" key={group} open={groupFields.some((item) => item.field.visibility === 'primary')}>
          <summary>{group}</summary>
          <div className="socket-field-list">
            {groupFields.map(({ direction, port, field }) => {
              const connected = connectedHandles.has(field.handleId ?? '');
              return (
                <div className="socket-field-row" key={`${direction}:${port.id}:${field.id}`}>
                  <div><strong>{field.label}</strong><span>{direction === 'input' ? '输入' : '输出'} / {port.id}</span></div>
                  <code>{field.type}{field.unit ? ` ${field.unit}` : ''}</code>
                  <span className={connected ? 'socket-status connected' : 'socket-status'}>{connected ? '由上游提供' : '未连接'}</span>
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
      <select aria-label={field.id} value={String(value ?? '')} disabled={disabled} onChange={(event) => onChange(event.target.value)}>
        <option value="" disabled={field.required}>{field.required ? '请选择…' : '未设置'}</option>
        {field.enumValues.map((item) => <option value={item} key={item}>{item}</option>)}
      </select>
    );
  }
  if (field.widget === 'checkbox' || field.type === 'bool') {
    return <input type="checkbox" checked={Boolean(value)} disabled={disabled} onChange={(event) => onChange(event.target.checked)} />;
  }
  if (field.widget === 'json' || field.widget === 'array' || field.widget === 'object') {
    return <ParameterInput field={field} current={value} disabled={disabled} commit={onChange} />;
  }
  const numeric = field.widget === 'number' || field.type === 'float64' || field.type === 'int64';
  return <input type={numeric ? 'number' : 'text'} value={formatInputValue(value)} disabled={disabled} onChange={(event) => onChange(event.target.value)} />;
}
