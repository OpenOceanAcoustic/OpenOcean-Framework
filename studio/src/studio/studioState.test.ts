import { describe, expect, it } from 'vitest';

import { initialStudioState, studioReducer, type StudioAssetTab } from './studioState';

const workflow: StudioAssetTab = {
  assetId: 'asset.workflow',
  name: 'Main Workflow',
  assetType: 'workflow_blueprint',
  sessionId: 'session.workflow',
  revision: 4,
  digest: 'sha256:workflow',
};

const functionAsset: StudioAssetTab = {
  assetId: 'asset.function',
  name: 'Normalize',
  assetType: 'function_blueprint',
  sessionId: 'session.function',
  revision: 2,
  digest: 'sha256:function',
};

describe('studioReducer', () => {
  it('starts in a scratch workspace with explicit panel defaults', () => {
    expect(initialStudioState.workspaceMode).toBe('scratch');
    expect(initialStudioState.leftPanel).toBe('project');
    expect(initialStudioState.rightPanel).toBe('inspector');
    expect(initialStudioState.bottomPanel).toBe('problems');
    expect(initialStudioState.serviceHealth).toBe('connecting');
  });

  it('opens assets once and activates the most recently opened asset', () => {
    const opened = studioReducer(initialStudioState, { type: 'asset/open', asset: workflow });
    const duplicated = studioReducer(opened, { type: 'asset/open', asset: workflow });
    const second = studioReducer(duplicated, { type: 'asset/open', asset: functionAsset });

    expect(second.openAssets).toEqual([workflow, functionAsset]);
    expect(second.activeAssetId).toBe(functionAsset.assetId);
  });

  it('selects the nearest remaining tab when an active asset closes', () => {
    const state = {
      ...initialStudioState,
      workspaceMode: 'project' as const,
      openAssets: [workflow, functionAsset],
      activeAssetId: functionAsset.assetId,
    };

    const closed = studioReducer(state, { type: 'asset/close', assetId: functionAsset.assetId });

    expect(closed.openAssets).toEqual([workflow]);
    expect(closed.activeAssetId).toBe(workflow.assetId);
  });

  it('records run-scoped breakpoints and watches without duplicates', () => {
    const withBreakpoint = studioReducer(initialStudioState, {
      type: 'breakpoint/add',
      breakpoint: { id: 'bp.1', nodeId: 'node.1', boundary: 'before_node', enabled: true },
    });
    const duplicateBreakpoint = studioReducer(withBreakpoint, {
      type: 'breakpoint/add',
      breakpoint: { id: 'bp.1', nodeId: 'node.1', boundary: 'after_node', enabled: true },
    });
    const withWatch = studioReducer(duplicateBreakpoint, {
      type: 'watch/add',
      watch: { id: 'watch.1', label: 'Frequency', path: 'input.freq', status: 'pending' },
    });

    expect(withWatch.breakpoints).toHaveLength(1);
    expect(withWatch.breakpoints[0].boundary).toBe('after_node');
    expect(withWatch.watches).toHaveLength(1);
  });
});
