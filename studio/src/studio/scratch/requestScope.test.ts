import { describe, expect, it } from 'vitest';
import { RequestScope } from './requestScope';

describe('request ownership across asset and run changes', () => {
  it('rejects an older navigation response arriving after the newer response', async () => {
    const scope = new RequestScope();
    let finishOld!: () => void;
    const oldCompletion = new Promise<void>((resolve) => { finishOld = resolve; });
    const oldMayCommit = scope.next();
    let visible = '';
    const old = oldCompletion.then(() => { if (oldMayCommit()) visible = 'old asset'; });
    const currentMayCommit = scope.next();
    if (currentMayCommit()) visible = 'current asset';
    finishOld();
    await old;
    expect(visible).toBe('current asset');
  });

  it('invalidates every pending result on run switch or unmount', () => {
    const scope = new RequestScope();
    const snapshot = scope.capture();
    const report = scope.capture();
    scope.invalidate();
    expect(snapshot()).toBe(false);
    expect(report()).toBe(false);
    expect(scope.capture()()).toBe(true);
  });
});

it('does not submit a queued edit after switching its authoring session', async () => {
  const { AuthoringQueue } = await import('../authoringQueue');
  const scope = new RequestScope();
  const queue = new AuthoringQueue(scope.capture());
  let release!: () => void;
  const gate = new Promise<void>((resolve) => { release = resolve; });
  const first = queue.run(() => gate);
  let submitted = false;
  const second = queue.run(async () => { submitted = true; });
  // Let the first operation enter while the second remains queued.
  await Promise.resolve();
  scope.invalidate();
  release();
  await first;
  await expect(second).rejects.toThrow('queued edit was not submitted');
  expect(submitted).toBe(false);
});
