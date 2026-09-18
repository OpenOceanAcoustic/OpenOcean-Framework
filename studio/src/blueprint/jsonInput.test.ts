import { describe, expect, it } from 'vitest';
import { encodeJsonRequest, parseJsonInput, validateJsonValue } from './jsonInput';

describe('JSON authoring numeric and structural boundaries', () => {
  it('rejects duplicate keys including equivalent escape spelling', () => {
    expect(() => parseJsonInput('{"a":1,"a":2}')).toThrow();
    expect(() => parseJsonInput('{"a":1,"\\u0061":2}')).toThrow();
    expect(parseJsonInput('{"literal":"true"}')).toEqual({ literal: 'true' });
  });
  it('rejects overflow, underflow and integers that JavaScript cannot preserve', () => {
    for (const text of ['1e999', '1e-999', '9007199254740993', '{"value":9007199254740993}'])
      expect(() => parseJsonInput(text)).toThrow();
    expect(parseJsonInput('0e-999')).toBe(0);
    expect(encodeJsonRequest({ value: parseJsonInput('-0') })).toBe('{"value":0}');
    expect(() => encodeJsonRequest({ value: Infinity })).toThrow();
    expect(() => encodeJsonRequest({ value: 9007199254740992 })).toThrow();
  });
  it('rejects aliases, cycles and malformed Unicode before encoding', () => {
    expect(() => parseJsonInput('a: &x [*x]')).toThrow();
    const cycle: unknown[] = []; cycle.push(cycle);
    expect(() => validateJsonValue(cycle)).toThrow();
    expect(() => parseJsonInput('"\\ud800"')).toThrow();
    expect(() => parseJsonInput('['.repeat(66) + '0' + ']'.repeat(66))).toThrow();
    expect(encodeJsonRequest({ value: 'true', optional: undefined })).toBe('{"value":"true"}');
  });
});
