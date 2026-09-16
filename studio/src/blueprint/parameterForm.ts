import type { PluginInterfaceMetadata, PluginInspectResponse } from '../api/plugins';
import { parseJsonInput, validateJsonValue } from './jsonInput';

export interface ParameterForm {
  type: string;
  label?: string;
  description?: string;
  required?: boolean;
  unit?: string;
  min?: number;
  max?: number;
  choices?: string[];
  fields?: Record<string, ParameterForm>;
  items?: ParameterForm;
}

const cache = new WeakMap<PluginInterfaceMetadata, Record<string, ParameterForm>>();
const record = (value: unknown): value is Record<string, unknown> =>
  value !== null && typeof value === 'object' && !Array.isArray(value);

// The installed interface owns this exact closure. Do not resolve by a global
// latest-version catalog or infer compatibility from a current payload's shape.
export function parameterForms(metadata: PluginInspectResponse | undefined, schemaId: string) {
  const iface = metadata?.interfaces.find(item => item.schema_id === schemaId);
  if (!iface) return undefined;
  const cached = cache.get(iface);
  if (cached) return cached;
  const canonical = iface.interface_json.canonical_schema;
  const closure = canonical?.contract_package_closure;
  if (!Array.isArray(closure)) return undefined;
  const contracts = new Map<string, Record<string, unknown>>();
  if (closure.length > 256) throw new Error('参数契约依赖超过编辑预算');
  for (const encoded of closure) {
    // Compatibility decoding of the existing installed package format only.
    if (typeof encoded !== 'string') throw new Error('参数契约包必须使用已声明的编码');
    const pkg = parseJsonInput(encoded);
    if (!record(pkg) || pkg.format !== 'openocean.contract-package.v1' || !Array.isArray(pkg.contracts))
      throw new Error('参数契约包格式无效');
    for (const contract of pkg.contracts) {
      if (!record(contract) || typeof contract.id !== 'string' || contracts.has(contract.id))
        throw new Error('参数契约缺少唯一身份');
      contracts.set(contract.id, contract);
    }
  }
  let count = 0;
  function resolve(raw: Record<string, unknown>, ancestors: string[]): ParameterForm {
    if (++count > 10000 || ancestors.length > 16) throw new Error('参数表单超过展开预算');
    if (typeof raw.type !== 'string') throw new Error('参数缺少类型');
    const form: ParameterForm = { type: raw.type, required: raw.required !== false,
      label: typeof raw.display_name === 'string' ? raw.display_name : undefined,
      description: typeof raw.description === 'string' ? raw.description : undefined,
      unit: typeof raw.unit === 'string' ? raw.unit : undefined,
      min: typeof raw.min === 'number' ? raw.min : undefined,
      max: typeof raw.max === 'number' ? raw.max : undefined,
      choices: Array.isArray(raw.enum) && raw.enum.every(item => typeof item === 'string') ? raw.enum : undefined };
    if (raw.type === 'ref') {
      if (typeof raw.ref !== 'string' || ancestors.includes(raw.ref)) throw new Error('参数引用缺失或递归');
      const contract = contracts.get(raw.ref);
      if (!contract || !Array.isArray(contract.fields)) throw new Error(`找不到参数契约：${raw.ref}`);
      form.type = 'object';
      form.fields = Object.create(null) as Record<string, ParameterForm>;
      for (const child of contract.fields) {
        if (!record(child) || typeof child.id !== 'string' || Object.hasOwn(form.fields, child.id))
          throw new Error('参数字段缺少唯一标识');
        form.fields[child.id] = resolve(child, [...ancestors, raw.ref]);
      }
    } else if (raw.type === 'array') {
      if (typeof raw.items !== 'string') throw new Error('数组参数缺少元素类型');
      form.items = resolve(contracts.has(raw.items) ? { type: 'ref', ref: raw.items } : { type: raw.items }, ancestors);
    }
    return form;
  }
  const fields = resolve({ type: 'ref', ref: schemaId }, []).fields!;
  cache.set(iface, fields);
  return fields;
}

export function validateParameterForm(schema: ParameterForm, value: unknown, path: string): void {
  validateJsonValue(value);
  function check(form: ParameterForm, item: unknown, location: string) {
    const fail = (reason: string): never => { throw new Error(`${location}：${reason}`); };
    if (item == null) { if (form.required) fail('请填写必需参数'); return; }
    if (form.type === 'object') {
      if (!record(item)) return fail('需要对象');
      for (const [key, child] of Object.entries(form.fields ?? {})) check(child, item[key], `${location} / ${key}`);
    } else if (form.type === 'array') {
      if (!Array.isArray(item)) return fail('需要列表');
      item.forEach((child, index) => { if (form.items) check(form.items, child, `${location} / ${index + 1}`); });
    } else if (['float64', 'int64', 'uint64'].includes(form.type)) {
      if (typeof item !== 'number' || !Number.isFinite(item)) return fail('需要有效数值');
      if (form.type !== 'float64' && !Number.isSafeInteger(item)) fail('需要可精确表示的整数');
      if ((form.type === 'uint64' && item < 0) || (form.min != null && item < form.min) || (form.max != null && item > form.max)) fail('数值超出范围');
    } else if (form.type === 'bool' && typeof item !== 'boolean') fail('需要布尔值');
    else if (form.type === 'string' && typeof item !== 'string') fail('需要文本');
    if (form.choices?.length && !form.choices.includes(String(item))) fail('请选择声明的选项');
  }
  check(schema, value, path);
}
