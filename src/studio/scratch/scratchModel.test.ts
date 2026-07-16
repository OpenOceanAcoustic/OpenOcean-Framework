import { describe, expect, it } from 'vitest';

import { handlesFromEdges, runConsoleMessages } from './scratchModel';

describe('runConsoleMessages', () => {
  it('extracts bounded worker diagnostics from the nested run status', () => {
    const messages = runConsoleMessages({
      ok: true,
      run_id: 'oob-run',
      session_id: 'session',
      lifecycle: 'completed',
      snapshot_path: '',
      report_path: '',
      status: null,
      result: {
        result: {
          diagnostics: [
            { severity: 'info', node_id: 'OOB.Run', message: 'Total time: 74 milliseconds' },
            { severity: 'warning', node_id: 'OOB.Run', message: 'bounded warning' },
          ],
        },
      },
    });

    expect(messages).toEqual([
      '[info] [OOB.Run] Total time: 74 milliseconds',
      '[warning] [OOB.Run] bounded warning',
    ]);
  });

  it('ignores malformed diagnostics and caps the result count', () => {
    const diagnostics = Array.from({ length: 80 }, (_, index) => ({ message: `line ${index}` }));
    diagnostics.splice(2, 0, { message: '' });
    const messages = runConsoleMessages({
      ok: true,
      run_id: 'run',
      session_id: 'session',
      lifecycle: 'completed',
      snapshot_path: '',
      report_path: '',
      status: null,
      result: { result: { diagnostics } },
    });
    expect(messages).toHaveLength(64);
    expect(messages[0]).toBe('[info] line 0');
  });

  it('shows the diagnostic pin and field path for missing required sockets', () => {
    const messages = runConsoleMessages({
      ok: false,
      run_id: 'run',
      session_id: 'session',
      lifecycle: 'failed',
      snapshot_path: '',
      report_path: '',
      status: null,
      result: {
        result: {
          diagnostics: [{
            severity: 'error',
            node_id: 'OOB.ShdWriter',
            pin_id: 'input',
            field_path: 'sockets.input::plot_type',
            message: 'required input socket is not connected and has no payload/default',
          }],
        },
      },
    });

    expect(messages).toEqual([
      '[error] [OOB.ShdWriter] [input] [sockets.input::plot_type] required input socket is not connected and has no payload/default',
    ]);
  });
});

describe('handlesFromEdges', () => {
  it('scopes identical handle ids to their owning nodes', () => {
    const connected = handlesFromEdges([{
      id: 'branch-a-condition',
      source: 'value-source',
      sourceHandle: 'output::value',
      target: 'branch-a',
      targetHandle: 'condition::value',
    }]);

    expect(connected.get('branch-a')).toEqual(new Set(['condition::value']));
    expect(connected.get('branch-b')).toBeUndefined();
    expect(connected.get('value-source')).toEqual(new Set(['output::value']));
  });
});
