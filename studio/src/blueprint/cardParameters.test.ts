import { describe, expect, it } from 'vitest';
import { readCardParameters, regularAxis, resizeAxis } from './cardParameters';

describe('declared common parameter controls', () => {
  it('uses structured paths and explicit display-unit scales', () => {
    const result = readCardParameters({ version: 1, controls: [{ kind: 'uniform_axis',
      path: ['ranges_m'], label: '最大距离', unit: 'km', scale: 1000 }] });
    expect(result?.controls[0].path).toEqual(['ranges_m']);
    expect(result?.controls[0].scale).toBe(1000);
    expect(readCardParameters({ version: 1, controls: [{ kind: 'number', path: [], label: 'x' }] })?.error).toBeTruthy();
  });
  it('preserves endpoints and refuses implicit conversion of irregular axes', () => {
    const original = [50, 150, 250];
    expect(resizeAxis(regularAxis(original), 350, 4)).toEqual([50, 150, 250, 350]);
    expect(original).toEqual([50, 150, 250]);
    expect(() => regularAxis([0, 100, 250])).toThrow('非等距');
    expect(() => resizeAxis(original, 50, 4)).toThrow();
    expect(() => resizeAxis(original, 350, 3.5)).toThrow();
    expect(() => resizeAxis(original, Infinity, 4)).toThrow();
    expect(() => resizeAxis(original, 350, 10002)).toThrow();
  });
});
