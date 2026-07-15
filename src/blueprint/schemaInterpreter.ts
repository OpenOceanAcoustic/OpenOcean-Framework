import { parse as parseYaml } from 'yaml';
import type { PluginInspectResponse, PluginPayloadField, PluginPayloadGroup } from '../api/client';
import type { PluginNodeData, PortFieldView, PortGroupView, PortView } from '../components/PluginNode';
import type { SinkNodeData } from '../components/SinkNode';
import type { ValueControlNodeData } from '../components/ValueControlNode';

export interface StudioNodeLike {
  id: string;
  type?: string;
  data: unknown;
}

export interface ParsedFieldHandle {
  pin: string;
  field: string;
}

export interface SocketFieldItem {
  direction: 'input' | 'output';
  port: PortView;
  field: PortFieldView;
}

export function fieldsForSchema(
  metadata: PluginInspectResponse | undefined,
  schemaId: string | undefined,
): PortFieldView[] {
  if (!metadata || !schemaId) return [];
  const iface = metadata.interfaces.find((item) => item.schema_id === schemaId);
  const yamlFields = fieldsFromEditorYaml(iface?.editor_yaml);
  if (yamlFields.length > 0) return normalizeFields(yamlFields);
  const editorFields = iface?.editor_payload.fields;
  const canonicalFields = iface?.interface_json.canonical_schema?.fields;
  return normalizeFields(editorFields ?? canonicalFields ?? []);
}

export function groupsForSchema(
  metadata: PluginInspectResponse | undefined,
  schemaId: string | undefined,
): PortGroupView[] {
  if (!metadata || !schemaId) return [];
  const iface = metadata.interfaces.find((item) => item.schema_id === schemaId);
  const yamlGroups = groupsFromEditorYaml(iface?.editor_yaml);
  return normalizeGroups(yamlGroups.length > 0 ? yamlGroups : (iface?.editor_payload.groups ?? []));
}

export function fieldsFromEditorYaml(editorYaml?: string): PluginPayloadField[] {
  if (!editorYaml?.trim()) return [];
  try {
    const parsed = parseYaml(editorYaml) as unknown;
    if (!isRecord(parsed)) return [];
    const fields = parsed.fields;
    if (!Array.isArray(fields)) return [];
    return fields.filter(isRecord).map(normalizeYamlField);
  } catch {
    return [];
  }
}

export function groupsFromEditorYaml(editorYaml?: string): PluginPayloadGroup[] {
  if (!editorYaml?.trim()) return [];
  try {
    const parsed = parseYaml(editorYaml) as unknown;
    if (!isRecord(parsed) || !Array.isArray(parsed.groups)) return [];
    return parsed.groups.filter(isRecord).map((group) => ({
      path: stringValue(group.path),
      parent_path: optionalString(group.parent_path),
      display_name: optionalString(group.display_name),
      display_order: optionalNumber(group.display_order),
      description: optionalString(group.description),
      editor: isRecord(group.editor) ? {
        importance: optionalString(group.editor.importance),
        expansion: optionalString(group.editor.expansion),
      } : undefined,
    }));
  } catch {
    return [];
  }
}

export function normalizeGroups(groups: PluginPayloadGroup[]): PortGroupView[] {
  return groups.map((group) => ({
    path: group.path,
    parentPath: group.parent_path,
    label: group.display_name ?? group.path.split('.').at(-1) ?? group.path,
    displayOrder: group.display_order,
    description: group.description,
    importance: group.editor?.importance ?? 'normal',
    expansion: group.editor?.expansion ?? 'auto',
  }));
}

export function normalizeFields(fields: PluginPayloadField[]): PortFieldView[] {
  return [...fields]
    .sort((left, right) => {
      const leftRank = importanceRank(left.editor?.importance ?? left.editor?.visibility);
      const rightRank = importanceRank(right.editor?.importance ?? right.editor?.visibility);
      if (leftRank !== rightRank) return leftRank - rightRank;
      return (left.display_order ?? 9999) - (right.display_order ?? 9999);
    })
    .map((field) => ({
      id: field.id,
      label: field.display_name ?? field.id,
      type: field.type ?? 'unknown',
      required: Boolean(field.required),
      defaultValue: field.default_value,
      unit: field.unit,
      group: field.editor?.group ?? 'General',
      parentPath: field.editor?.parent_path,
      visibility: field.editor?.visibility ?? 'normal',
      importance: field.editor?.importance ?? field.editor?.visibility ?? 'normal',
      widget: field.editor?.widget ?? defaultWidgetForType(field.type),
      connectable: field.editor?.connectable ?? true,
      enumValues: field.enum_values,
      description: field.description,
    }));
}

export function payloadDraftsForNodes(
  nodes: StudioNodeLike[],
  samplePayload: Record<string, unknown> = {},
  persistedPayloads: Record<string, unknown> = {},
) {
  const drafts: Record<string, Record<string, unknown>> = {};
  nodes.forEach((node) => {
    const persisted = persistedPayloads[node.id];
    if (isRecord(persisted)) {
      drafts[node.id] = structuredClone(persisted);
      return;
    }
    if (node.type === 'valueControlNode') {
      const data = node.data as ValueControlNodeData;
      drafts[node.id] = { value: data.value ?? '' };
      return;
    }
    if (node.type === 'sinkNode') {
      const data = node.data as SinkNodeData;
      drafts[node.id] = data.path ? { path: data.path } : {};
      return;
    }
    const data = node.data as PluginNodeData | undefined;
    if (!data || !Array.isArray(data.inputs)) {
      drafts[node.id] = {};
      return;
    }
    drafts[node.id] = Object.keys(samplePayload).length > 0
      ? structuredClone(samplePayload)
      : defaultPayloadForNode(data);
  });
  return drafts;
}

export function defaultPayloadForNode(node: PluginNodeData) {
  const payload: Record<string, unknown> = {};
  node.inputs.forEach((port) => {
    port.fields.forEach((field) => {
      if (field.defaultValue === undefined || field.defaultValue === '') return;
      setPathValue(payload, field.id, parseDefaultValue(field));
    });
  });
  return payload;
}

export function controlValueField(
  data: ValueControlNodeData,
  payload: Record<string, unknown>,
): PortFieldView {
  const options = Array.isArray(payload.options)
    ? payload.options.filter((item): item is string => typeof item === 'string')
    : undefined;
  const kind = data.manifestNodeId.replace('Builtin.Value.', '');
  return {
    id: 'value',
    label: 'Value',
    type: controlTypeName(kind),
    required: true,
    group: 'Control',
    visibility: 'primary',
    widget: controlWidgetName(kind),
    connectable: false,
    enumValues: options,
  };
}

export function sinkPathField(): PortFieldView {
  return {
    id: 'path',
    label: 'Output path',
    type: 'string',
    required: false,
    group: 'Sink',
    visibility: 'primary',
    widget: 'text',
    connectable: false,
  };
}

export function groupSocketFields(fields: SocketFieldItem[]): Array<[string, SocketFieldItem[]]> {
  const grouped = new Map<string, SocketFieldItem[]>();
  fields.forEach((item) => {
    const group = item.field.group || 'General';
    grouped.set(group, [...(grouped.get(group) ?? []), item]);
  });
  return [...grouped.entries()];
}

export function controlKindForField(field: PortFieldView) {
  if (field.enumValues && field.enumValues.length > 0) {
    return 'enum';
  }
  if (field.widget === 'checkbox' || field.type === 'bool') {
    return 'bool';
  }
  if (field.widget === 'number' || field.type === 'float64' || field.type === 'int64') {
    return 'number';
  }
  if (field.widget === 'array' || field.type.startsWith('array') || field.type.includes('tensor')) {
    return 'array';
  }
  if (field.widget === 'json' || field.widget === 'object' || field.type === 'json') {
    return 'json';
  }
  if (field.widget === 'file' || field.type.includes('path')) {
    return 'file_path';
  }
  return 'string';
}

export function sinkKindForField(
  field: PortFieldView,
  sinkKind: 'save' | 'plot',
): 'save_json' | 'save_artifact' | 'plot_preview' {
  if (sinkKind === 'plot') return 'plot_preview';
  const artifactLike = field.id.toLowerCase().includes('artifact') ||
    field.type.toLowerCase().includes('artifact');
  return artifactLike ? 'save_artifact' : 'save_json';
}

export function sanitizeId(value: string): string {
  return value.replace(/[^a-zA-Z0-9_-]+/g, '_').replace(/^_+|_+$/g, '') || 'field';
}

export function parseDefaultValue(field: PortFieldView): unknown {
  if (field.defaultValue === undefined) return '';
  try {
    return JSON.parse(field.defaultValue);
  } catch {
    return field.defaultValue;
  }
}

export function normalizeFieldInput(field: PortFieldView, rawValue: unknown): unknown {
  if (field.widget === 'checkbox' || field.type === 'bool') return Boolean(rawValue);
  if (field.widget === 'number' || field.type === 'float64' || field.type === 'int64') {
    const parsed = Number(rawValue);
    return Number.isFinite(parsed) ? parsed : rawValue;
  }
  if (field.widget === 'json' || field.widget === 'array' || field.widget === 'object') {
    if (typeof rawValue !== 'string') return rawValue;
    try {
      return JSON.parse(rawValue);
    } catch {
      return rawValue;
    }
  }
  return rawValue;
}

export function setPathValue(payload: Record<string, unknown>, path: string, value: unknown) {
  const parts = path.split('.').filter(Boolean);
  if (parts.length === 0) return;
  let cursor: Record<string, unknown> = payload;
  parts.slice(0, -1).forEach((part) => {
    const existing = cursor[part];
    if (!existing || typeof existing !== 'object' || Array.isArray(existing)) {
      cursor[part] = {};
    }
    cursor = cursor[part] as Record<string, unknown>;
  });
  cursor[parts[parts.length - 1]] = value;
}

export function getPathValue(payload: Record<string, unknown>, path: string): unknown {
  const parts = path.split('.').filter(Boolean);
  let cursor: unknown = payload;
  for (const part of parts) {
    if (!cursor || typeof cursor !== 'object' || Array.isArray(cursor)) return '';
    cursor = (cursor as Record<string, unknown>)[part];
  }
  return cursor ?? '';
}

export function formatInputValue(value: unknown): string {
  if (value === undefined || value === null) return '';
  if (typeof value === 'object') return JSON.stringify(value);
  return String(value);
}

export function parseFieldHandle(handle?: string | null): ParsedFieldHandle | null {
  if (!handle) return null;
  const [pin, ...fieldParts] = handle.split('::');
  const field = fieldParts.join('::');
  if (!pin || !field) return null;
  return { pin, field };
}

export function pluginKey(pluginId: string, pluginVersion: string): string {
  return `${pluginId}@${pluginVersion}`;
}

function normalizeYamlField(field: Record<string, unknown>): PluginPayloadField {
  const editor = isRecord(field.editor) ? field.editor : {};
  return {
    id: stringValue(field.id),
    display_name: optionalString(field.display_name),
    display_order: optionalNumber(field.display_order),
    type: optionalString(field.type),
    required: optionalBoolean(field.required),
    default_value: optionalString(field.default_value),
    unit: optionalString(field.unit),
    description: optionalString(field.description),
    enum_values: Array.isArray(field.enum_values)
      ? field.enum_values.map((item) => String(item))
      : undefined,
    editor: {
      display_order: optionalNumber(editor.display_order),
      display_name: optionalString(editor.display_name),
      group: optionalString(editor.group),
      parent_path: optionalString(editor.parent_path),
      visibility: optionalString(editor.visibility),
      importance: optionalString(editor.importance),
      widget: optionalString(editor.widget),
      connectable: optionalBoolean(editor.connectable),
    },
  };
}

function defaultWidgetForType(type?: string) {
  if (type === 'float64' || type === 'int64') return 'number';
  if (type === 'bool') return 'checkbox';
  if (type === 'json' || type === 'array_float64' || type === 'tensor_float64') return 'json';
  return 'text';
}

function controlTypeName(kind: string): string {
  if (kind === 'Number') return 'float64';
  if (kind === 'Bool') return 'bool';
  if (kind === 'Array') return 'array';
  if (kind === 'Json') return 'json';
  return 'string';
}

function controlWidgetName(kind: string): string {
  if (kind === 'Number') return 'number';
  if (kind === 'Bool') return 'checkbox';
  if (kind === 'Enum') return 'select';
  if (kind === 'Array') return 'array';
  if (kind === 'Json') return 'json';
  return 'text';
}

function importanceRank(value?: string) {
  if (value === 'critical') return 0;
  if (value === 'primary') return 1;
  if (value === 'normal') return 2;
  if (value === 'advanced') return 3;
  if (value === 'hidden') return 4;
  return 2;
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function stringValue(value: unknown): string {
  return typeof value === 'string' ? value : String(value ?? '');
}

function optionalString(value: unknown): string | undefined {
  return typeof value === 'string' ? value : undefined;
}

function optionalNumber(value: unknown): number | undefined {
  return typeof value === 'number' && Number.isFinite(value) ? value : undefined;
}

function optionalBoolean(value: unknown): boolean | undefined {
  return typeof value === 'boolean' ? value : undefined;
}
