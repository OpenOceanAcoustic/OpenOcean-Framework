import { useEffect, useState } from 'react';
import { parseJsonInput } from '../blueprint/jsonInput';
import type { PortFieldView } from './PluginNode';

export function ValidatedFieldInput({ field, current, disabled, commit, ariaLabel }: {
  field: PortFieldView; current: unknown; disabled?: boolean; commit: (value: unknown) => void;
  ariaLabel?: string;
}) {
  const display = (value: unknown) => typeof value === 'object' ? JSON.stringify(value) : String(value ?? '');
  const [text, setText] = useState(display(current));
  const [error, setError] = useState('');
  useEffect(() => { setText(display(current)); setError(''); }, [current]);
  const validate = () => {
    try {
      let value: unknown = text;
      if (field.widget === 'number' || ['float64', 'int64'].includes(field.type)) {
        if (!text.trim()) {
          if (field.required) throw new Error('请输入数值');
          setError(''); commit(null); return;
        }
        const number = parseJsonInput(text);
        if (typeof number !== 'number') throw new Error('请输入数值');
        if (!Number.isFinite(number) || (field.type === 'int64' && !Number.isSafeInteger(number))) throw new Error('数值无效');
        if ((field.min != null && number < field.min) || (field.max != null && number > field.max)) throw new Error('数值超出范围');
        value = number;
      } else if (['json', 'array', 'object'].includes(field.widget) || field.type === 'json') {
        value = parseJsonInput(text);
        if (field.widget === 'array' && !Array.isArray(value)) throw new Error('请输入数组');
      }
      setError(''); commit(value);
    } catch (reason) { setError(reason instanceof Error ? reason.message : '输入无效'); }
  };
  return <div><input className="node-field-editor nodrag" aria-label={ariaLabel ?? field.id}
    type={field.widget === 'number' || ['float64', 'int64'].includes(field.type) ? 'number' : 'text'}
    min={field.min ?? undefined} max={field.max ?? undefined} step={field.type === 'int64' ? 1 : 'any'}
    aria-invalid={!!error} value={text} disabled={disabled}
    onChange={event => { setText(event.target.value); setError(''); }} onBlur={validate} />
    {error ? <span role="alert">{error}</span> : null}</div>;

}
