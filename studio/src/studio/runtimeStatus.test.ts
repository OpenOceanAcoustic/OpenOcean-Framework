import { describe, expect, it } from 'vitest';

import { mapRuntimeEventsToNodeStates, type NodeRuntimeStateMap } from './runtimeStatus';

describe('mapRuntimeEventsToNodeStates', () => {
  it('maps lifecycle and cache events to stable node display states', () => {
    const states = mapRuntimeEventsToNodeStates([
      { event_name: 'runtime.node.started', attributes: { node_id: 'source' } },
      { event_name: 'runtime.node.cache_hit', attributes: { node_id: 'cached' } },
      { event_name: 'runtime.node.failed', attributes: { node_id: 'failed' } },
      { event_name: 'runtime.node.paused', attributes: { node_id: 'paused' } },
      { event_name: 'runtime.node.canceled', attributes: { node_id: 'canceled' } },
    ]);

    expect(states).toEqual({
      source: 'running',
      cached: 'cache-hit',
      failed: 'failed',
      paused: 'paused',
      canceled: 'canceled',
    });
  });

  it('keeps prior terminal facts when unrelated events arrive', () => {
    const previous: NodeRuntimeStateMap = { node: 'succeeded' };
    const states = mapRuntimeEventsToNodeStates(
      [{ event_name: 'scheduler.tick', attributes: { sequence: 2 } }],
      previous,
    );

    expect(states).toEqual(previous);
  });

  it('accepts flattened service events and lets newer facts win', () => {
    const states = mapRuntimeEventsToNodeStates([
      { type: 'node.running', node_id: 'node' },
      { type: 'node.completed', node_id: 'node', status: 'success' },
    ]);

    expect(states.node).toBe('succeeded');
  });

  it('recognizes the Engine task_skipped_by_cache event as a cache hit', () => {
    const states = mapRuntimeEventsToNodeStates([{ type: 'task_skipped_by_cache', node_id: 'cached' }]);
    expect(states.cached).toBe('cache-hit');
  });

  it('keeps the original failure visible when an explicit recovery route handles it', () => {
    const states = mapRuntimeEventsToNodeStates([
      { type: 'task_failed', node_id: 'writer' },
      {
        type: 'control_outcome_routed',
        node_id: 'writer',
        outcome_class: 'failure',
        route_kind: 'explicit_successor',
        failure_handled: true,
      },
    ]);

    expect(states.writer).toBe('failed-recovered');
  });
});
