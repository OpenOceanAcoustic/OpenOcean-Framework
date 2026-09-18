import { beforeEach, describe, expect, it, vi } from 'vitest';

import { getPluginEditorDescription, inspectPlugin } from '../api/client';
import { loadGraphPluginMetadata } from './loadPluginMetadata';

vi.mock('../api/client', () => ({
  getPluginEditorDescription: vi.fn(),
  inspectPlugin: vi.fn(),
}));

describe('loadGraphPluginMetadata', () => {
  beforeEach(() => vi.clearAllMocks());

  it('does not request package metadata for Framework language and flow nodes', async () => {
    const loaded = await loadGraphPluginMetadata({
      id: 'function',
      nodes: [
        { id: 'entry', plugin_id: 'openocean.language', plugin_version: '1', manifest_node_id: 'Language.Entry' },
        { id: 'branch', plugin_id: 'openocean.flow', plugin_version: '1', manifest_node_id: 'Flow.Branch' },
      ],
      edges: [],
    }, {});

    expect(loaded).toEqual({});
    expect(getPluginEditorDescription).not.toHaveBeenCalled();
    expect(inspectPlugin).not.toHaveBeenCalled();
  });
});
