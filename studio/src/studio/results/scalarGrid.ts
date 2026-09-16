export interface ScalarGrid {
  format: 'openocean.scalar-grid.v1'; title?: string;
  x: { label: string; unit: string; values: number[] };
  y: { label: string; unit: string; values: number[] };
  values: number[]; valid: boolean[];
  value: { label: string; unit: string; reference: string };
}
export const MAX_SCALAR_GRID_CELLS = 262144;
const object = (x: unknown): x is Record<string, unknown> => typeof x === 'object' && x !== null && !Array.isArray(x);
export function parseScalarGrid(value: unknown): ScalarGrid {
  if (!object(value) || value.format !== 'openocean.scalar-grid.v1') throw new Error('结果未声明标量网格展示格式');
  for (const name of ['x', 'y']) {
    const axis = value[name];
    if (!object(axis) || typeof axis.label !== 'string' || typeof axis.unit !== 'string' ||
      !Array.isArray(axis.values) || axis.values.length === 0 || axis.values.length > 65536 ||
      !axis.values.every(v => typeof v === 'number' && Number.isFinite(v))) throw new Error('网格坐标无效');
    const coordinates = axis.values as number[];
    const direction = coordinates.length > 1 ? Math.sign(coordinates[1] - coordinates[0]) : 1;
    if (direction === 0 || coordinates.some((v, i) => i > 0 && Math.sign(v - coordinates[i - 1]) !== direction))
      throw new Error('网格坐标必须严格单调');
    if (!cellBoundaries(coordinates).every(Number.isFinite)) throw new Error('坐标范围溢出');
  }
  const nx = (value.x as ScalarGrid['x']).values.length;
  const ny = (value.y as ScalarGrid['y']).values.length;
  if (nx * ny > MAX_SCALAR_GRID_CELLS || !Array.isArray(value.values) || value.values.length !== nx * ny ||
    !value.values.every(v => typeof v === 'number' && Number.isFinite(v)) ||
    !Array.isArray(value.valid) || value.valid.length !== nx * ny || !value.valid.every(v => typeof v === 'boolean'))
    throw new Error('网格数据或有效性掩码与坐标不一致，最多支持 262,144 个数据点');
  if (!object(value.value) || !['label', 'unit', 'reference'].every(k => typeof (value.value as Record<string, unknown>)[k] === 'string'))
    throw new Error('缺少数值单位或参考说明');
  if (value.title !== undefined && typeof value.title !== 'string') throw new Error('展示标题无效');
  return value as unknown as ScalarGrid;
}
export function sampleIndices(length: number, limit = 256): number[] {
  const count = Math.min(length, limit);
  return Array.from({ length: count }, (_, i) => count <= 1 ? 0 : Math.floor(i * (length - 1) / (count - 1)));
}
export function cellBoundaries(coordinates: number[]): number[] {
  if (coordinates.length === 1) return [0, 1];
  const first = coordinates[0] - (coordinates[1] - coordinates[0]) / 2;
  const last = coordinates.at(-1)! + (coordinates.at(-1)! - coordinates.at(-2)!) / 2;
  if (!Number.isFinite(first) || !Number.isFinite(last) || !Number.isFinite(last - first)) return [NaN];
  return [0, ...coordinates.slice(1).map((v, i) => (coordinates[i] + (v - coordinates[i]) / 2 - first) / (last - first)), 1];
}
