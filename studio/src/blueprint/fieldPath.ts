export type FieldPath = readonly (string | number)[];
export function fieldPath(value: unknown): FieldPath {
  if (!Array.isArray(value) || value.length > 64) throw new Error('Invalid field path');
  for (const item of value) {
    if (typeof item === 'string') { if (!item || item.includes('\0') || item.length > 4096) throw new Error('Invalid field key'); }
    else if (typeof item !== 'number' || !Number.isSafeInteger(item) || item < 0) throw new Error('Invalid array index');
  }
  return Object.freeze([...value]);
}
// Explicit legacy wire grammar only. Literal dotted keys use a one-segment array.
export function legacyFieldPath(value: string): FieldPath { return fieldPath(value ? value.split('.') : []); }
export function samePath(left: FieldPath, right: FieldPath) { return left.length === right.length && left.every((x, i) => x === right[i]); }
export function readPath(root: unknown, path: FieldPath): unknown {
  let current = root;
  for (const segment of path) {
    if (typeof segment === 'number') {
      if (!Array.isArray(current) || segment >= current.length) return undefined;
      current = current[segment];
    } else {
      if (!current || typeof current !== 'object' || Array.isArray(current) || !Object.hasOwn(current, segment)) return undefined;
      current = (current as Record<string, unknown>)[segment];
    }
  }
  return current;
}
export function assignPath(root: Record<string, unknown>, path: FieldPath, value: unknown) {
  if (!path.length) throw new Error('Whole-object replacement requires a document operation');
  let current: Record<string, unknown> | unknown[] = root;
  path.forEach((segment, index) => {
    if (typeof segment === 'number' ? !Array.isArray(current) : Array.isArray(current)) throw new Error('Field path container mismatch');
    if (typeof segment === 'number' && Array.isArray(current) && segment >= current.length) throw new Error('Field array index is out of range');
    if (index === path.length - 1) {
      Object.defineProperty(current, segment, { value: structuredClone(value), writable: true, enumerable: true, configurable: true });
      return;
    }
    const record = current as Record<string | number, unknown>;
    if (!Object.hasOwn(record, segment)) {
      if (typeof path[index + 1] === 'number') throw new Error('Array containers must already exist');
      Object.defineProperty(record, segment, { value: {}, writable: true, enumerable: true, configurable: true });
    }
    const next = record[segment];
    if (!next || typeof next !== 'object') throw new Error('Field path traverses a scalar');
    current = next as Record<string, unknown> | unknown[];
  });
}
export interface SocketEndpoint { pin: string; path: FieldPath }
let nextRegistryId = 0;
interface HandleTrie { children: Map<string | number, HandleTrie>; handle?: string }
export class SocketHandleRegistry {
  private roots = new Map<string, HandleTrie>();
  private readonly generation = nextRegistryId++;
  private entries = new Map<string, SocketEndpoint>();
  register(pin: string, path: FieldPath): string {
    const normalized = fieldPath(path);
    let trie = this.roots.get(pin);
    if (!trie) { trie = { children: new Map() }; this.roots.set(pin, trie); }
    for (const segment of normalized) {
      let child: HandleTrie | undefined = trie.children.get(segment);
      if (!child) { child = { children: new Map() }; trie.children.set(segment, child); }
      trie = child;
    }
    if (trie.handle) return trie.handle;
    if (this.entries.size >= 65536) throw new Error('Graph socket budget exceeded');
    const id = `socket-${this.generation}-${this.entries.size}`;
    trie.handle = id;
    this.entries.set(id, Object.freeze({ pin, path: normalized }));
    return id;
  }
  resolve(id?: string | null): SocketEndpoint | null { return id ? this.entries.get(id) ?? null : null; }
}
