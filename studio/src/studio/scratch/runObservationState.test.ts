import { describe, expect, it } from 'vitest';
import type { RunResponse } from '../../api/runs';
import { isConfirmedTerminal, needsReconciliation, observationPollInterval, ownsRunAdmission } from './runObservationState';
const run: RunResponse = { ok: false, run_id: 'r', session_id: 's', lifecycle: 'running', snapshot_path: '', report_path: '', result: null, status: null };
describe('run observation ownership', () => {
  it('keeps uncertain terminal legacy facts bound and observable', () => {
    const legacy = { ...run, lifecycle: 'failed', status: { reconciliation_required: true } };
    expect(needsReconciliation(legacy)).toBe(true);
    expect(ownsRunAdmission(legacy)).toBe(true);
    expect(isConfirmedTerminal(legacy)).toBe(false);
    expect(observationPollInterval(legacy)).toBe(1000);
  });
  it('stops automatic retries at manual reconciliation without freeing admission', () => {
    const unknown = { ...run, reconciliation_state: 'manual_required' as const };
    expect(observationPollInterval(unknown)).toBe(false);
    expect(ownsRunAdmission(unknown)).toBe(true);
  });
  it('releases confirmed terminal runs', () => {
    const done = { ...run, lifecycle: 'completed', reconciliation_state: 'resolved' as const };
    expect(isConfirmedTerminal(done)).toBe(true);
    expect(ownsRunAdmission(done)).toBe(false);
  });
});
