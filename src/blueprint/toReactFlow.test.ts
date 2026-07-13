import { describe, expect, it } from 'vitest';

import { graphToReactFlow } from './toReactFlow';

describe('graphToReactFlow', () => {
  it('represents an empty Blueprint as an empty canvas', () => {
    const converted = graphToReactFlow({ id: 'asset.empty', nodes: [], edges: [] });

    expect(converted).toEqual({ nodes: [], edges: [] });
  });
});
