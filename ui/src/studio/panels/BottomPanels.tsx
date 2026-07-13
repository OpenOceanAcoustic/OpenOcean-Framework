import { CircleCheck, FileClock, TerminalSquare } from 'lucide-react';

import type { FileContentResponse } from '../../api/client';
import { artifactPreview, type SnapshotSummary } from '../scratch/scratchModel';
import type { StudioProblem } from '../studioState';
import { PanelEmptyState } from './PanelEmptyState';

export function ProblemsPanel({ problems }: { problems: StudioProblem[] }) {
  if (problems.length === 0) {
    return <PanelEmptyState icon={<CircleCheck size={18} />} title="No problems" detail="Compiler and runtime diagnostics will appear here." />;
  }
  return <div className="problems-list">{problems.map((problem) => <div className={`problem-row ${problem.severity}`} key={problem.id}><strong>{problem.severity}</strong><span>{problem.message}</span><code>{problem.source ?? 'studio'}</code></div>)}</div>;
}

export function OutputPanel({
  mode,
  snapshot,
  report,
  operationLog,
  resultSummary,
  onModeChange,
}: {
  mode: 'log' | 'snapshot' | 'report';
  snapshot: FileContentResponse | null;
  report: FileContentResponse | null;
  operationLog: string[];
  resultSummary: SnapshotSummary | null;
  onModeChange: (mode: 'log' | 'snapshot' | 'report') => void;
}) {
  return (
    <div className="studio-output-panel">
      <div className="studio-output-toolbar">
        <div className="segmented compact">
          <button type="button" className={mode === 'log' ? 'active' : ''} onClick={() => onModeChange('log')}>Log</button>
          <button type="button" className={mode === 'snapshot' ? 'active' : ''} onClick={() => onModeChange('snapshot')} disabled={!snapshot}>Snapshot</button>
          <button type="button" className={mode === 'report' ? 'active' : ''} onClick={() => onModeChange('report')} disabled={!report}>Report</button>
        </div>
        {resultSummary ? <span>{resultSummary.outcome} / {resultSummary.outputs.length} outputs</span> : <span>No materialized result</span>}
      </div>
      <pre className="studio-output-content"><TerminalSquare size={13} /> {artifactPreview(mode, snapshot, report, operationLog)}</pre>
    </div>
  );
}

export function HistoryPanel() {
  return <PanelEmptyState icon={<FileClock size={18} />} title="No project history" detail="Scratch sessions are ephemeral. Open a project to inspect journal-backed Undo/Redo transactions." />;
}
