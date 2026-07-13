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
});
