import { afterEach, describe, expect, it, vi } from 'vitest';

import { startRun } from './runs';

describe('run submission defaults', () => {
  afterEach(() => vi.unstubAllGlobals());

  it('keeps full trace generation opt-in for a normal run', async () => {
    const fetch = vi.fn(async (_input: RequestInfo | URL, _init?: RequestInit) => new Response(JSON.stringify({
      ok: true,
      run_id: 'run-1',
      session_id: 'session-1',
      lifecycle: 'queued',
      snapshot_path: '',
      report_path: '',
      result: null,
      status: null,
    }), { status: 200, headers: { 'Content-Type': 'application/json' } }));
    vi.stubGlobal('fetch', fetch);

    await startRun('session-1', 'run-1', 'workflow');

    expect(fetch).toHaveBeenCalledOnce();
    const [, init] = fetch.mock.calls[0];
    expect(JSON.parse(String(init?.body))).toMatchObject({
      write_report: true,
      write_trace: false,
    });
  });
});
