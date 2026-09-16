import type { RunResponse } from '../../api/runs';

export function needsReconciliation(run: RunResponse | undefined): boolean {
  return Boolean(run && (['required', 'in_progress', 'manual_required'].includes(run.reconciliation_state ?? '') ||
    (!run.reconciliation_state && (run.lifecycle === 'reconciling' || run.status?.reconciliation_required === true))));
}
export function ownsRunAdmission(run: RunResponse | undefined): boolean {
  return Boolean(run && (needsReconciliation(run) || ['queued', 'running', 'pausing', 'paused', 'resuming', 'cancelling'].includes(run.lifecycle)));
}
export function isConfirmedTerminal(run: RunResponse | undefined): boolean {
  return Boolean(run && !needsReconciliation(run) && ['completed', 'completed_with_recovery', 'failed', 'cancelled', 'canceled'].includes(run.lifecycle));
}
export function observationPollInterval(run: RunResponse | undefined): number | false {
  if (run?.reconciliation_state === 'manual_required') return false;
  return ownsRunAdmission(run) && run?.lifecycle !== 'paused' ? 1000 : false;
}
export function reconciliationLabel(run: RunResponse | undefined): string {
  if (run?.reconciliation_state === 'manual_required') return '待人工对账';
  return needsReconciliation(run) ? '待对账' : '已确认';
}
