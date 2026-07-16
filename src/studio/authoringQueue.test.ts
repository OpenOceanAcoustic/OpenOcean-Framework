import { describe, expect, it } from 'vitest';

import { AuthoringQueue } from './authoringQueue';

describe('AuthoringQueue', () => {
  it('serializes authoring operations even when callers do not await earlier work', async () => {
    const queue = new AuthoringQueue();
    const order: string[] = [];
    let releaseCreate: (() => void) | undefined;

    const created = queue.run(async () => {
      order.push('create:start');
      await new Promise<void>((resolve) => { releaseCreate = resolve; });
      order.push('create:end');
      return 'created';
    });
    const selected = queue.run(async () => {
      order.push('mode');
      return 'hybrid_token';
    });
    const added = queue.run(async () => {
      order.push('node');
      return 'Flow.Entry';
    });

    await Promise.resolve();
    expect(order).toEqual(['create:start']);
    releaseCreate?.();

    await expect(Promise.all([created, selected, added])).resolves.toEqual([
      'created', 'hybrid_token', 'Flow.Entry',
    ]);
    expect(order).toEqual(['create:start', 'create:end', 'mode', 'node']);
  });

  it('continues after a rejected operation without hiding that rejection', async () => {
    const queue = new AuthoringQueue();
    const failed = queue.run(async () => { throw new Error('revision conflict'); });
    const recovered = queue.run(async () => 'next mutation');

    await expect(failed).rejects.toThrow('revision conflict');
    await expect(recovered).resolves.toBe('next mutation');
  });
});
