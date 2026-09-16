import { useEffect, useRef, useState } from 'react';
import { validateParameterForm, type ParameterForm } from '../blueprint/parameterForm';
import { parseJsonInput } from '../blueprint/jsonInput';
import type { PortFieldView } from './PluginNode';
import { ValidatedFieldInput } from './ValidatedFieldInput';

export function ParameterInput({ field, current, disabled, commit }: {
  field: PortFieldView; current: unknown; disabled?: boolean; commit: (value: unknown) => void;
}) {
  if (field.form && ['object', 'array'].includes(field.form.type)) {
    return <StructuredParameterInput field={field} schema={field.form} current={current} disabled={disabled} commit={commit} />;
  }
  if (['json', 'object', 'array'].includes(field.widget) || field.type === 'json') {
    return <details className="parameter-form nodrag nowheel"><summary>高级编辑</summary>
      <p>插件尚未提供可展开的参数描述，此字段暂用 JSON 编辑。</p>
      <ValidatedFieldInput field={field} current={current} disabled={disabled} commit={commit} />
    </details>;
  }
  return <ValidatedFieldInput field={field} current={current} disabled={disabled} commit={commit} />;
}

function StructuredParameterInput({ field, schema, current, disabled, commit }: {
  field: PortFieldView; schema: ParameterForm; current: unknown; disabled?: boolean; commit: (value: unknown) => void;
}) {
  const [draft, setDraft] = useState<unknown>(() => structuredClone(current));
  const [error, setError] = useState('');
  const root = useRef<HTMLDivElement>(null);
  useEffect(() => { setDraft(structuredClone(current)); setError(''); }, [current]);
  function apply() {
    if (disabled) return;
    const invalid = root.current?.querySelector<HTMLInputElement>('input:invalid, select:invalid');
    if (invalid) { invalid.reportValidity(); setError('请修正标记的输入项'); return; }
    try { validateParameterForm(schema, draft, field.label); commit(structuredClone(draft)); setError(''); }
    catch (reason) { setError(reason instanceof Error ? reason.message : '参数无效'); }
  }
  const summary = current == null ? '未设置' : Array.isArray(current) ? `${current.length} 项` : '分组表单';
  return <details className="parameter-form nodrag nowheel" onDoubleClick={event => event.stopPropagation()}>
    <summary>编辑 {field.label} · {summary}</summary>
    <div ref={root} className="parameter-form-body">
      <FormValue schema={schema} value={draft} label={field.label} disabled={disabled}
        change={value => { setDraft(value); setError(''); }} depth={0} />
      {error ? <span role="alert">{error}</span> : null}
      <div className="parameter-form-actions">
        <button type="button" disabled={disabled} onClick={apply}>应用参数</button>
        <button type="button" disabled={disabled} onClick={() => { setDraft(structuredClone(current)); setError(''); }}>撤销未应用修改</button>
      </div>
    </div>
  </details>;
}

function FormValue({ schema, value, label, disabled, change, depth }: {
  schema: ParameterForm; value: unknown; label: string; disabled?: boolean; change: (value: unknown) => void; depth: number;
}) {
  const [limit, setLimit] = useState(20);
  if (depth > 16) return <span role="alert">参数嵌套超过编辑预算</span>;
  const complex = schema.type === 'object' || schema.type === 'array';
  if (complex && value == null) return <button type="button" disabled={disabled}
    onClick={() => change(schema.type === 'array' ? [] : {})}>设置 {label}</button>;
  const clear = !schema.required && value != null ? <button type="button" disabled={disabled}
    aria-label={`清空 ${label}`} onClick={() => change(null)}>清空</button> : null;
  if (schema.type === 'object') {
    if (!value || typeof value !== 'object' || Array.isArray(value)) return <span role="alert">{label}：已有值不是对象</span>;
    const object = value as Record<string, unknown>;
    return <div className="parameter-object">{Object.entries(schema.fields ?? {}).map(([key, child]) => {
      const childLabel = child.label || key;
      const editor = <FormValue schema={child} value={object[key]} label={`${label} / ${childLabel}`}
        disabled={disabled} depth={depth + 1} change={next => change({ ...object, [key]: next })} />;
      return ['object', 'array'].includes(child.type)
        ? <details key={key}><summary>{childLabel}{child.required ? ' *' : '（可选）'}</summary>{editor}</details>
        : <div className="parameter-form-row" key={key} title={child.description}>
          <span>{childLabel}{child.unit ? ` (${child.unit})` : ''}{child.required ? ' *' : ''}</span>{editor}
        </div>;
    })}{clear}</div>;
  }
  if (schema.type === 'array') {
    if (!Array.isArray(value) || !schema.items) return <span role="alert">{label}：缺少有效列表或元素描述</span>;
    const items = schema.items;
    return <div className="parameter-array">
      {value.slice(0, limit).map((item, index) => <div className="parameter-array-row" key={index}>
        <span>{index + 1}</span><FormValue schema={items} value={item} label={`${label} / ${index + 1}`}
          disabled={disabled} depth={depth + 1} change={next => change(value.map((old, i) => i === index ? next : old))} />
        <button type="button" aria-label={`删除 ${label} / ${index + 1}`} disabled={disabled}
          onClick={() => change(value.filter((_, i) => i !== index))}>删除</button>
      </div>)}
      {value.length > limit ? <button type="button" onClick={() => setLimit(limit + 20)}>显示更多（共 {value.length} 项）</button> : null}
      <button type="button" disabled={disabled || value.length >= 10000} onClick={() => {
        // A new row is an incomplete draft, never an invented physical zero.
        change([...value, items.type === 'object' ? {} : items.type === 'array' ? [] : null]);
        setLimit(Math.max(limit, value.length + 1));
      }}>添加一项</button>{clear}
    </div>;
  }
  if (schema.choices?.length) return <div className="parameter-scalar">
    <select aria-label={label} value={typeof value === 'string' ? value : ''} disabled={disabled}
      onChange={event => change(event.target.value)}><option value="" disabled>请选择</option>
      {schema.choices.map(item => <option key={item} value={item}>{item}</option>)}
    </select>{clear}</div>;
  if (schema.type === 'bool') return <select aria-label={label} disabled={disabled}
    value={value == null ? '' : String(value)} onChange={event => change(event.target.value === 'true')}>
    <option value="" disabled>请选择</option><option value="true">是</option><option value="false">否</option>
  </select>;
  if (['float64', 'int64', 'uint64', 'string'].includes(schema.type)) {
    return <div className="parameter-scalar"><ScalarInput schema={schema} value={value} label={label} disabled={disabled} change={change} />{clear}</div>;
  }
  return <span className="small-muted">{label}：{value == null ? '未设置' : '已保留原值'}；此类型需要专用导入器。</span>;
}

function ScalarInput({ schema, value, label, disabled, change }: {
  schema: ParameterForm; value: unknown; label: string; disabled?: boolean; change: (value: unknown) => void;
}) {
  const [text, setText] = useState(String(value ?? ''));
  const input = useRef<HTMLInputElement>(null);
  useEffect(() => { setText(String(value ?? '')); input.current?.setCustomValidity(''); }, [value]);
  const numeric = schema.type !== 'string';
  return <input ref={input} aria-label={label} type={numeric ? 'number' : 'text'} value={text}
    disabled={disabled} required={numeric && schema.required} min={schema.min} max={schema.max}
    step={schema.type === 'float64' ? 'any' : numeric ? 1 : undefined}
    onChange={event => {
      event.target.setCustomValidity('');
      setText(event.target.value);
      if (!numeric) change(event.target.value);
      else if (!event.target.validity.badInput) {
        try { change(event.target.value === '' ? null : parseJsonInput(event.target.value)); }
        catch (reason) { event.target.setCustomValidity(reason instanceof Error ? reason.message : '数值无效'); }
      }
    }} />;
}
