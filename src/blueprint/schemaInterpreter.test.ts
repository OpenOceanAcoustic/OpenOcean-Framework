import { describe, expect, it } from 'vitest';

import { payloadDraftsForNodes } from './schemaInterpreter';

describe('payloadDraftsForNodes', () => {
  it('keeps an empty Blueprint placeholder free of plugin payload state', () => {
    const drafts = payloadDraftsForNodes([{
      id: 'asset.empty',
      data: { label: 'Empty Graph' },
    }]);

    expect(drafts).toEqual({ 'asset.empty': {} });
  });

  it('prefers persisted BlueprintDocument payloads over regenerated schema defaults', () => {
    const node = {
      id: 'plugin',
      type: 'pluginNode',
      data: {
        label: 'SHD Writer',
        nodeId: 'plugin',
        inputs: [{
          id: 'input',
          label: 'Input',
          schemaId: 'oob.shd_writer.request.v2',
          fields: [{
            id: 'attenuation',
            label: 'Attenuation',
            type: 'float64',
            required: true,
            group: 'SHD Header',
            visibility: 'primary',
            widget: 'number',
            connectable: true,
          }],
        }],
        outputs: [],
      },
    };
    const drafts = payloadDraftsForNodes(
      [node],
      {},
      { plugin: { attenuation: 0 } },
    );

    expect(drafts.plugin).toEqual({ attenuation: 0 });
  });
});
