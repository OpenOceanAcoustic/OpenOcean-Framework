import { assignPath, legacyFieldPath, readPath } from '../blueprint/fieldPath';
import { regularAxis, resizeAxis, type CardParameter } from '../blueprint/cardParameters';
import { validateParameterForm, type ParameterForm } from '../blueprint/parameterForm';
import { ValidatedFieldInput } from './ValidatedFieldInput';
import type { PluginNodeData, PortFieldView } from './PluginNode';

function binding(node: PluginNodeData, control: CardParameter) {
  for (const port of node.parameters ?? []) for (const field of port.fields) {
    const path = field.path ?? legacyFieldPath(field.id);
    if (!path.length || !path.every((part, i) => part === control.path[i])) continue;
    const supplied = readPath(node.payload ?? {}, path);
    const base = supplied === undefined ? field.defaultData : supplied;
    const form: ParameterForm = field.form ?? { type: field.type, required: field.required,
      min: field.min ?? undefined, max: field.max ?? undefined };
    let leaf = form, current = base;
    const relative = control.path.slice(path.length);
    for (const part of relative) {
      if (typeof part === 'number') {
        if (leaf.type !== 'array' || !leaf.items || !Array.isArray(current) || part >= current.length)
          throw new Error('参数未配置，请先完成高级设置');
        if (control.singleItem && current.length !== 1) throw new Error('当前配置包含多项，请在高级设置中分别编辑');
        leaf = leaf.items;
      } else {
        if (leaf.type !== 'object' || !leaf.fields?.[part]) throw new Error('常用参数路径不属于已安装契约');
        leaf = leaf.fields[part];
      }
      current = readPath(current, [part]);
    }
    const commit = (value: unknown) => {
      const next = { value: structuredClone(base) };
      if (relative.length) assignPath(next, ['value', ...relative], value);
      else next.value = value;
      validateParameterForm(form, next.value, control.label);
      node.onFieldValueChange?.(node.nodeId, port.id, field, next.value);
    };
    return { current, leaf, commit };
  }
  throw new Error('常用参数未绑定到插件声明的参数，请检查编辑描述');
}

export function CommonParameters({ node }: { node: PluginNodeData }) {
  if (!node.cardParameters) return null;
  return <div className="node-common-parameters nodrag nowheel" onDoubleClick={event => event.stopPropagation()}>
    {node.cardParameters.error ? <span role="alert">{node.cardParameters.error}</span> : null}
    {node.cardParameters.controls.map((control, i) => <CommonParameter key={i} node={node} control={control} />)}
  </div>;
}

function CommonParameter({ node, control }: { node: PluginNodeData; control: CardParameter }) {
  try {
    const { current, leaf, commit } = binding(node, control);
    if (control.kind === 'uniform_axis') {
      if (leaf.type !== 'array' || leaf.items?.type !== 'float64') throw new Error('采样控件需要数值数组契约');
      const axis = regularAxis(current);
      return <div>
        <NumberSetting label={control.label} unit={control.unit} value={axis.at(-1)! / control.scale}
          disabled={node.disabled} commit={end => commit(resizeAxis(axis, end * control.scale, axis.length))} />
        <NumberSetting label={control.countLabel ?? '采样点数'} value={axis.length} integer min={2} max={10001}
          disabled={node.disabled} commit={count => commit(resizeAxis(axis, axis.at(-1)!, count))} />
      </div>;
    }
    if (!['float64', 'int64', 'uint64'].includes(leaf.type)) throw new Error('数值控件未绑定数值类型');
    return <NumberSetting label={control.label} unit={control.unit}
      value={typeof current === 'number' ? current / control.scale : undefined}
      integer={leaf.type !== 'float64' && control.scale === 1}
      min={leaf.min === undefined ? undefined : leaf.min / control.scale}
      max={leaf.max === undefined ? undefined : leaf.max / control.scale}
      disabled={node.disabled} commit={value => commit(value * control.scale)} />;
  } catch (error) {
    return <div className="small-muted">{control.label}：{error instanceof Error ? error.message : '参数不可编辑'}</div>;
  }
}

function NumberSetting({ label, unit, value, integer, min, max, disabled, commit }: {
  label: string; unit?: string; value?: number; integer?: boolean; min?: number; max?: number;
  disabled?: boolean; commit: (value: number) => void;
}) {
  const field: PortFieldView = { id: label, label, type: integer ? 'int64' : 'float64', required: true,
    group: '', visibility: 'primary', widget: 'number', connectable: false, min, max };
  return <div className="node-common-setting">
    <span>{label}{unit ? ` (${unit})` : ''}</span>
    <ValidatedFieldInput field={field} current={value} disabled={disabled}
      commit={next => { if (next !== value) commit(next as number); }} />
  </div>;
}
