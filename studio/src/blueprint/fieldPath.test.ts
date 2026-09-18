import { describe, expect, it } from 'vitest';
import { assignPath, fieldPath, readPath, SocketHandleRegistry } from './fieldPath';

describe('structured field identities', () => {
  it('distinguishes dotted keys, literal numeric keys and array indices', () => {
    const value = { 'a.b': 3, a: { b: 4 }, array: [5], object: { '0': 6 } };
    expect(readPath(value, ['a.b'])).toBe(3);
    expect(readPath(value, ['a', 'b'])).toBe(4);
    expect(readPath(value, ['array', 0])).toBe(5);
    expect(readPath(value, ['array', '0'])).toBeUndefined();
    expect(readPath(value, ['object', '0'])).toBe(6);
    expect(readPath(value, ['object', 0])).toBeUndefined();
    expect(() => fieldPath([-1])).toThrow();
  });
  it('registry handles preserve delimiter-bearing identities and reject stale generations', () => {
    const first = new SocketHandleRegistry();
    const left = first.register('x::y', ['z']);
    const right = first.register('x', ['y::z']);
    expect(left).not.toBe(right);
    expect(first.resolve(left)).toEqual({ pin: 'x::y', path: ['z'] });
    const second = new SocketHandleRegistry();
    second.register('x::y', ['z']);
    expect(second.resolve(left)).toBeNull();
  });
  it('assignment cannot mutate prototypes or caller-owned input values', () => {
    const root: Record<string, unknown> = {};
    const input = { value: 'true' };
    assignPath(root, ['__proto__', 'payload'], input);
    input.value = 'changed';
    expect(readPath(root, ['__proto__', 'payload'])).toEqual({ value: 'true' });
    expect(({} as Record<string, unknown>).payload).toBeUndefined();
    expect(() => assignPath(root, ['missing', 0], 'invalid')).toThrow();
  });
});
