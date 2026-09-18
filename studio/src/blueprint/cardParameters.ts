import { fieldPath, type FieldPath } from './fieldPath';
import { parseJsonInput } from './jsonInput';

export interface CardParameter {
  kind: 'number' | 'uniform_axis';
  path: FieldPath;
  label: string;
  unit?: string;
  scale: number;
  countLabel?: string;
  singleItem?: boolean;
}
export interface CardParameters { controls: CardParameter[]; error?: string }

let profiles: Readonly<Record<string, { manifest_node_id: string; parameters: CardParameters }>> = {};
let profileError = '';

export async function loadCardProfiles(): Promise<void> {
  const url = import.meta.env.VITE_OPENOCEAN_CARD_PROFILES;
  if (!url) return;
  try {
    const response = await fetch(url, { signal: AbortSignal.timeout(5000) });
    if (!response.ok) throw new Error('无法加载常用参数配置');
    const text = await response.text();
    if (new TextEncoder().encode(text).length > 256 * 1024) throw new Error('常用参数配置超过大小限制');
    const raw = parseJsonInput(text) as { format?: string; profiles?: Record<string, { manifest_node_id: string; parameters: unknown }> };
    if (raw.format !== 'openocean.card-profiles.v1' || !raw.profiles || Array.isArray(raw.profiles) ||
        typeof raw.profiles !== 'object' || Object.keys(raw.profiles).length > 256) throw new Error('常用参数配置格式无效');
    const entries = Object.entries(raw.profiles).map(([id, entry]) => {
      if (!entry || typeof entry.manifest_node_id !== 'string') throw new Error('常用参数配置缺少节点身份');
      const parameters = readCardParameters(entry.parameters);
      if (!parameters || parameters.error) throw new Error(parameters?.error ?? '缺少参数描述');
      return [id, { manifest_node_id: entry.manifest_node_id, parameters }] as const;
    });
    profiles = Object.freeze(Object.fromEntries(entries));
  } catch (error) { profileError = error instanceof Error ? error.message : '常用参数配置加载失败'; }
}

export function cardParametersForNode(profileId: unknown, manifestNodeId?: string): CardParameters | undefined {
  if (typeof profileId !== 'string' || !profileId) return undefined;
  const entry = Object.hasOwn(profiles, profileId) ? profiles[profileId] : undefined;
  if (profileError || !entry || entry.manifest_node_id !== manifestNodeId)
    return { controls: [], error: profileError || '此节点的常用参数配置不可用，请使用高级设置' };
  return entry.parameters;
}

// Authored presentation hints select existing parameters; they never define a contract.
export function readCardParameters(raw: unknown): CardParameters | undefined {
  if (raw === undefined) return undefined;
  try {
    if (!raw || typeof raw !== 'object' || Array.isArray(raw)) throw new Error('常用参数描述无效');
    const value = raw as Record<string, unknown>;
    if (value.version !== 1 || !Array.isArray(value.controls) || value.controls.length > 16)
      throw new Error('常用参数描述版本或数量无效');
    return { controls: value.controls.map(item => {
      if (!item || typeof item !== 'object' || !['number', 'uniform_axis'].includes(item.kind) ||
          typeof item.label !== 'string' || !item.label || item.label.length > 100 ||
          (item.unit !== undefined && typeof item.unit !== 'string') ||
          (item.count_label !== undefined && typeof item.count_label !== 'string'))
        throw new Error('常用参数缺少有效的控件、名称或单位');
      const scale = item.scale ?? 1;
      if (typeof scale !== 'number' || !Number.isFinite(scale) || scale <= 0)
        throw new Error('参数单位换算无效');
      const path = fieldPath(item.path);
      if (!path.length) throw new Error('常用参数必须绑定已声明的字段');
      return { kind: item.kind, path, label: item.label, unit: item.unit, scale,
        countLabel: item.count_label, singleItem: item.single_item === true };
    }) };
  } catch (error) {
    return { controls: [], error: error instanceof Error ? error.message : '常用参数描述无效' };
  }
}

export function regularAxis(value: unknown): number[] {
  if (!Array.isArray(value) || value.length < 2 || value.length > 10001 ||
      !value.every(item => typeof item === 'number' && Number.isFinite(item)))
    throw new Error('请在高级设置中提供至少两个有效采样点');
  const step = (value.at(-1)! - value[0]) / (value.length - 1);
  if (step <= 0 || value.some((item, i) => Math.abs(item - (value[0] + i * step)) >
      1e-9 * Math.max(1, Math.abs(item), Math.abs(step))))
    throw new Error('当前为非等距采样，请在高级设置中编辑；不会自动替换为等距网格');
  return value;
}

export function resizeAxis(axis: number[], end: number, count: number): number[] {
  if (!Number.isFinite(end) || end <= axis[0] || !Number.isSafeInteger(count) || count < 2 || count > 10001)
    throw new Error('终点必须大于起点，点数须为 2～10001 的整数');
  return Array.from({ length: count }, (_, i) => i === count - 1 ? end : axis[0] + (end - axis[0]) * i / (count - 1));
}
