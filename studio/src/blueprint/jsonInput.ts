import { parseDocument, visit } from 'yaml';

const MAX_BYTES = 16 * 1024 * 1024;
const MAX_NODES = 1_000_000;
const encoder = new TextEncoder();

// Browser numbers cannot preserve arbitrary int64/uint64 JSON literals. Refuse
// values outside the safe integer subset instead of changing them on commit.
export function validateJsonValue(value: unknown): void {
  const ancestors = new Set<object>();
  let nodes = 0;
  let bytes = 0;
  function check(item: unknown, depth: number) {
    if (++nodes > MAX_NODES || depth > 64) throw new Error('JSON 超出结构预算');
    if (typeof item === 'string') {
      for (const scalar of item) {
        const code = scalar.charCodeAt(0);
        if (scalar.length === 1 && code >= 0xd800 && code <= 0xdfff) throw new Error('JSON 包含无效 Unicode');
      }
      bytes += encoder.encode(item).byteLength + 2;
    } else if (typeof item === 'number') {
      if (!Number.isFinite(item) || Object.is(item, -0) || (Number.isInteger(item) && !Number.isSafeInteger(item)))
        throw new Error('数值超出前端可精确表示的范围');
      bytes += String(item).length;
    } else if (item === null || typeof item === 'boolean') bytes += 5;
    else if (item && typeof item === 'object') {
      if (ancestors.has(item)) throw new Error('JSON 不能包含循环引用');
      if (!Array.isArray(item) && Object.getPrototypeOf(item) !== Object.prototype && Object.getPrototypeOf(item) !== null)
        throw new Error('只能提交普通 JSON 对象');
      ancestors.add(item);
      bytes += 2;
      try {
        if (Array.isArray(item)) for (const child of item) { bytes++; check(child, depth + 1); }
        else for (const [key, child] of Object.entries(item)) {
          if (child === undefined) continue; // Explicit optional request DTO members.
          check(key, depth + 1); bytes += 2; check(child, depth + 1);
        }
      } finally { ancestors.delete(item); }
    } else throw new Error('值不是 JSON 数据');
    if (bytes > MAX_BYTES) throw new Error('JSON 超出字节预算');
  }
  check(value, 0);
}

export function parseJsonInput(text: string): unknown {
  if (text.length > MAX_BYTES || encoder.encode(text).byteLength > MAX_BYTES) throw new Error('JSON 超出字节预算');
  // Native JSON syntax remains authoritative: no YAML extensions are accepted.
  const value: unknown = JSON.parse(text);
  validateJsonValue(value);
  // Existing YAML library parses the original JSON subset independently, so
  // duplicate keys cannot disappear through JSON.parse's last-value behavior.
  const document = parseDocument(text, { schema: 'json', strict: true, uniqueKeys: true });
  if (document.errors.length) throw new Error(document.errors[0].message);
  visit(document, {
    Scalar(_key, scalar) {
      if (typeof scalar.value === 'number' && scalar.value === 0 && scalar.source &&
          /[1-9]/.test(scalar.source.replace(/[eE].*$/, '')))
        throw new Error('浮点数下溢，不能静默转换为零');
    },
  });
  return value;
}

export function encodeJsonRequest(value: unknown): string {
  validateJsonValue(value);
  const text = JSON.stringify(value);
  if (encoder.encode(text).byteLength > MAX_BYTES) throw new Error('JSON 超出字节预算');
  return text;
}
