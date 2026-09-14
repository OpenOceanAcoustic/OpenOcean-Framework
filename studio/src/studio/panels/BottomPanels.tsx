import { CircleCheck, FileClock, TerminalSquare } from 'lucide-react';

import type { FileContentResponse, StructuredContentResponse, ProjectHistoryResponse } from '../../api/client';
import { artifactPreview, type SnapshotSummary } from '../scratch/scratchModel';
import type { StudioProblem } from '../studioState';
import { ScalarGridPreview } from '../results/ScalarGridPreview';
import { PanelEmptyState } from './PanelEmptyState';

export function ProblemsPanel({ problems, onNavigate }: {
  problems: StudioProblem[]; onNavigate?: (problem: StudioProblem) => void;
}) {
  if (problems.length === 0) {
    return <PanelEmptyState icon={<CircleCheck size={18} />} title="暂无问题" detail="编译器和运行时诊断将显示在此处。" />;
  }
  return <div className="problems-list">{problems.map((problem) => <div className={`problem-row ${problem.severity}`} key={problem.id}><strong>{problem.severity}</strong><span>{problem.message}{problem.suggestion ? <small>{problem.suggestion}</small> : null}</span>
    {onNavigate && (problem.nodeId || problem.assetId) ? <button type="button" className="problem-location"
      title={[problem.callSite, problem.assetId, problem.nodeId, problem.pinId, problem.fieldPath].filter(Boolean).join(' / ')}
      onClick={() => onNavigate(problem)}>定位 {problem.nodeId || problem.assetId}</button> : null}
    <code>{problem.source ?? 'studio'}</code></div>)}</div>;
}

export function OutputPanel({
  mode,
  runId = "",
  snapshot,
  report,
  operationLog,
  resultSummary,
  onModeChange,
}: {
  mode: 'log' | 'snapshot' | 'report';
  runId?: string;
  snapshot: StructuredContentResponse | null;
  report: FileContentResponse | null;
  operationLog: string[];
  resultSummary: SnapshotSummary | null;
  onModeChange: (mode: 'log' | 'snapshot' | 'report') => void;
}) {
  return (
    <div className="studio-output-panel">
      <div className="studio-output-toolbar">
        <div className="segmented compact">
          <button type="button" className={mode === 'log' ? 'active' : ''} onClick={() => onModeChange('log')}>控制台</button>
          <button type="button" className={mode === 'snapshot' ? 'active' : ''} onClick={() => onModeChange('snapshot')} disabled={!snapshot}>运行快照</button>
          <button type="button" className={mode === 'report' ? 'active' : ''} onClick={() => onModeChange('report')} disabled={!report}>报告</button>
        </div>
        {resultSummary ? <span>{resultSummary.outcome} / {resultSummary.outputs.length} 个输出</span> : <span>尚无已物化结果</span>}
      </div>
      {mode !== "log" && resultSummary && runId ? <ScalarGridPreview key={runId} runId={runId} outputs={resultSummary.outputs} /> : null}
      <pre className="studio-output-content"><TerminalSquare size={13} /> {artifactPreview(mode, snapshot, report, operationLog)}</pre>
    </div>
  );
}

export function HistoryPanel({ transactions }: { transactions: ProjectHistoryResponse['transactions'] }) {
  if (transactions.length === 0) {
    return <PanelEmptyState icon={<FileClock size={18} />} title="暂无项目历史" detail="打开项目并提交资产事务后，此处将显示持久历史。" />;
  }
  return <div className="studio-panel-list">{[...transactions].reverse().map((transaction) => (
    <div className="studio-list-row" key={transaction.transaction_id}>
      <code>{transaction.sequence}</code>
      <div><strong>{transaction.author}</strong><span>{transaction.affected_assets.length} asset(s)</span></div>
      <span className="studio-state-chip">{transaction.relation === 1 ? 'undo' : transaction.relation === 2 ? 'redo' : 'commit'}</span>
    </div>
  ))}</div>;
}
