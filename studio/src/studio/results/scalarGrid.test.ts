import { describe, expect, it } from 'vitest';
import { cellBoundaries, parseScalarGrid, sampleIndices } from './scalarGrid';
const preview = () => ({ format: 'openocean.scalar-grid.v1',
  x: { label: 'horizontal', unit: 'm', values: [0, 1] },
  y: { label: 'vertical', unit: 'm', values: [0, 2] },
  values: [1, 2, 3, 4], valid: [true, false, true, true],
  value: { label: 'Scalar', unit: 'dB', reference: 'provider declared reference' } });
describe('explicit scalar-grid presentation', () => {
  it('accepts a 301 by 501 grid without changing its values or validity mask', () => {
    const nx = 501, ny = 301;
    const grid = { ...preview(),
      x: { label: 'range', unit: 'm', values: Array.from({ length: nx }, (_, i) => i * 100) },
      y: { label: 'depth', unit: 'm', values: Array.from({ length: ny }, (_, i) => i * 5000 / 300) },
      values: Array.from({ length: nx * ny }, (_, i) => i / 100),
      valid: Array.from({ length: nx * ny }, (_, i) => i !== 1000) };
    const parsed = parseScalarGrid(grid);
    expect(parsed.values).toBe(grid.values);
    expect(parsed.valid[1000]).toBe(false);
    expect(parsed.values).toHaveLength(150801);
    const axis = Array.from({ length: 513 }, (_, i) => i);
    expect(() => parseScalarGrid({ ...grid, x: { ...grid.x, values: axis },
      y: { ...grid.y, values: axis }, values: Array(513 * 513).fill(1),
      valid: Array(513 * 513).fill(true) })).toThrow('262,144');
  });
  it('retains masks, axis units and reference without guessing domain fields', () => {
    const parsed = parseScalarGrid(preview());
    expect(parsed.valid[1]).toBe(false);
    expect(parsed.value.reference).toBe('provider declared reference');
    expect(() => parseScalarGrid({ tl: [1, 2, 3, 4] })).toThrow();
  });
  it('rejects invalid dimensions, nonmonotonic coordinates and excessive samples', () => {
    expect(() => parseScalarGrid({ ...preview(), values: [1] })).toThrow();
    expect(() => parseScalarGrid({ ...preview(), valid: [true] })).toThrow();
    expect(() => parseScalarGrid({ ...preview(), x: { label: 'x', unit: 'm', values: [1, 1] } })).toThrow();
    expect(() => parseScalarGrid({ ...preview(), values: [NaN, 1, 2, 3] })).toThrow();
    expect(() => parseScalarGrid({ ...preview(), x: { label: 'x', unit: 'm', values: Array.from({ length: 65537 }, (_, i) => i) } })).toThrow();
  });
  it('bounds rendered samples and supports explicitly ordered descending axes', () => {
    const indices = sampleIndices(65536);
    expect(indices).toHaveLength(256);
    expect(indices[0]).toBe(0);
    expect(indices.at(-1)).toBe(65535);
    expect(cellBoundaries([10, 4, 0])[0]).toBe(0);
    expect(cellBoundaries([10, 4, 0]).at(-1)).toBe(1);
  });
});
