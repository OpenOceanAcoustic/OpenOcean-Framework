export type NodeRuntimeState =
  | 'idle'
  | 'running'
  | 'succeeded'
  | 'failed'
  | 'failed-recovered'
  | 'paused'
  | 'canceled'
  | 'skipped'
  | 'cache-hit';

export type NodeRuntimeStateMap = Record<string, NodeRuntimeState>;

export function mapRuntimeEventsToNodeStates(
  events: Array<Record<string, unknown>>,
  previous: NodeRuntimeStateMap = {},
): NodeRuntimeStateMap {
  const next = { ...previous };
  for (const event of events) {
    const attributes = isRecord(event.attributes) ? event.attributes : {};
    const nodeId = stringValue(event.node_id) ?? stringValue(attributes.node_id);
    if (!nodeId) continue;
    const eventName = (
      stringValue(event.event_name) ??
      stringValue(event.type) ??
      stringValue(event.name) ??
      ''
    ).toLowerCase();
    const failureHandled = booleanValue(event.failure_handled) ?? booleanValue(attributes.failure_handled);
    const outcomeClass = (
      stringValue(event.outcome_class) ?? stringValue(attributes.outcome_class) ?? ''
    ).toLowerCase();
    if (eventName.includes('control_outcome_routed') && failureHandled && outcomeClass === 'failure') {
      next[nodeId] = 'failed-recovered';
      continue;
    }
    const explicitStatus = (stringValue(event.status) ?? stringValue(attributes.status) ?? '').toLowerCase();
    const state = eventState(`${eventName} ${explicitStatus}`);
    if (state) next[nodeId] = state;
  }
  return next;
}

function eventState(value: string): NodeRuntimeState | null {
  if (value.includes('cache') && (value.includes('hit') || value.includes('skip'))) return 'cache-hit';
  if (/fail|error/.test(value)) return 'failed';
  if (/cancel/.test(value)) return 'canceled';
  if (/pause/.test(value)) return 'paused';
  if (/skip/.test(value)) return 'skipped';
  if (/complete|succeed|success/.test(value)) return 'succeeded';
  if (/start|running|before/.test(value)) return 'running';
  return null;
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function stringValue(value: unknown): string | undefined {
  return typeof value === 'string' && value.length > 0 ? value : undefined;
}

function booleanValue(value: unknown): boolean | undefined {
  return typeof value === 'boolean' ? value : undefined;
}
